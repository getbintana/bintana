# El ámbito de formulario, construido

**Estado: adoptado, 2026-11-26; segunda pasada 2026-11-28.** El feature está en
el runtime, la guía lo enseña y el árbol usa los nombres desnudos. Este archivo
conserva cómo se construyó, lo que se midió y las trampas que encontró; el
diseño y las alternativas están en [`form-scope-plan.md`](../../form-scope-plan.md).

## Qué corre

`tests/widgets`' `FormScope` es un formulario real, con cinco controles, un
panel anidado y un `Timer` como part. Sus métodos escriben los nombres del
`.form` desnudos:

```js
SelfCheck(check) {
    Txt.Text = "hola";
    Lbl.Text  = Txt.Text;
    LblInner.Text = "adentro";
    Clock.Delay = 5000;
}
```

`WidgetsForm` lo construye y le pasa su `eq`; cada caso es una aserción de la
suite, no una corrida aparte:

```sh
./tests/run.sh widgets FormScope            # el test, en un Xvfb
./build/bintana check tests/widgets         # el proyecto, sin ventana
```

Los casos que afirma, todos con el compilador de verdad y el formulario
cargado:

| caso | qué prueba |
|---|---|
| lectura y escritura | `Txt.Text` y `Lbl.Text` |
| asignación compuesta | `Lbl.Text += "!"` |
| llamada | `Btn.EventNames()` |
| control anidado | `LblInner` dentro de `Panel1` |
| part | `Clock`, el `Timer` de `components` |
| función anidada | una `function` normal ve el formulario |
| arrow | una arrow ve el formulario |
| `this.` | sigue siendo el formulario |
| local | `const Lbl` gana y no toca el control |
| parámetro | `ParamWins(Lbl)` gana |
| control en código | `this.Extra` existe; `Extra` desnudo no |
| clave de objeto | `{ Lbl: 7 }` no se reescribe |
| solo lectura | `Btn = 1` y `delete Btn` se rechazan al compilar |
| sin `.form` | una clase sin `.form` no tiene ámbito |
| clase anidada | una clase dentro de un método no hereda el ámbito |
| constructor y estático | no tienen ámbito |

## Cómo está hecho

- **Fork, parche 22.** `quickjs.h` gana `JS_SetFormScopeHandler`: el parser
  pregunta, por clase, qué nombres declara su `.form`. En el cuerpo de la clase
  guarda los nombres como átomos; en cada método de instancia agrega una
  variable oculta `<form>`, la inicializa desde `this` al entrar y compila un
  nombre desnudo del `.form` como `<form>.Nombre`. El nombre `<form>` no es un
  identificador que el lexer pueda producir, así que no colisiona con nada.
- **Runtime.** `bta_form_scope_install` (en `bta_form.c`) recorre el proyecto y
  sus librerías una vez, lee cada `.form` antes de compilar el primer `.js`, y
  arma `clase → nombres`. También arma el **conjunto reservado**: las
  declaraciones de nivel superior de todos los fuentes (`bta_symbols`, el
  mismo parser del IDE) más los nombres del runtime. Un `.form` roto se
  saltea: el loader lo reporta cuando se usa. `bta_form_scope_clear` saca el
  handler antes del contexto.
- **Dos `.form` con el mismo nombre corto.** El handler recibe el archivo que se
  compila y elige el `.form` **hermano**; así el `Stepper` raíz y
  `Gadgets/Stepper` -- dos clases `Stepper` distintas -- no comparten los
  nombres. Es lo que usa el namespace de `tests/widgets`.
- **Mismo bytecode que `this.`.** `Btn1.Text` compila a `get_loc <form>;
  get_field Btn1; get_field Text`, la misma lectura de propiedad que
  `this.Btn1.Text`. Lo único que paga cada llamada es un `push_this` y un
  `put_loc` para la variable oculta; no hay un lookup por nombre en runtime.
- **Solo lectura.** Un nombre desnudo es una lectura: `Btn1.Text = ...` sí,
  pero `Btn1 = ...`, `Btn1++` y `delete Btn1` se rechazan donde se escriben,
  con la oración que dice `this.Btn1` si de verdad se quiere reemplazar o
  borrar la propiedad. Es la recomendación de la revisión, no la regla 3 del
  plan (que compilaba la asignación a `this.Nombre`); cambiarla es borrar el
  bloque de rechazo.
- **`new` no reescribe.** Un control es un objeto y nunca un constructor:
  `new Config()` es la clase del proyecto aunque el formulario tenga un part
  `Config`. Sin esta excepción se rompían `examples/uptime` (`new Config`) y
  `tests/widgets` (`new Split`).
- **Un nombre reservado no puede ser un control.** Si un control se llama como
  una clase, una función, un `const`/`let`/`var` de nivel superior, un
  `import`/`export` o un nombre del runtime, el `.form` **no carga**:
  `MainForm.form: 'Config' is also a class in Config.js: rename the control`.
  El conjunto reservado sale de `bta_symbols` sobre cada fuente, con las
  variables locales descartadas por el span de su función. La tabla del plan
  queda implementada por el lado ruidoso: un nombre externo no se sombrea en
  silencio.
- **Los controles del árbol se renombraron** para poder rechazar: `Config` →
  `Cfg` (uptime), `Split` → `Split1` (IDE y widgets), `Message` → `TxtMessage`
  (GitForm), `Grid` → `Grid1` (invoices, sales, sheets) y `Sheet` → `SheetView`
  (ReportForm). Los usos son `this.` y los handlers `Nombre_Evento`; la clase y
  el tipo no cambian.
- **El check no da falso positivo.** `lib/check/Names.js` gana un `formFile`:
  en el archivo de la clase que tiene el `.form`, un nombre del formulario ya no
  se reporta como un `this.` olvidado. Un typo (`Labl1`) sigue avisando.

## Medidas

- **Demanda.** 113 pares `.form` + `.js` versionados; **2.602** usos de
  `this.<control del propio .form>` (IDE 662, examples 961, tests 820, lib 159).
- **Colisiones.** Un nombre de control contra un global del runtime
  (`Message`, en `GitForm`), cuatro contra declaraciones del proyecto
  (`Board`, `Config`, `Files`, `Line`).
- **Tamaño del parche.** 368 líneas en el fork: 345 en `quickjs.c`, 29 en
  `quickjs.h`, 5 en `quickjs-atom.h`. Dos mil líneas menos que los 21 parches
  que ya tenía el fork, y no toca el intérprete, el GC, el parser de JSON ni
  los módulos.
- **Suite.** En el PoC, `./tests/run.sh` verde: ide 3988, widgets 7088,
  markdown 172, qr 120, report 265, smoke 209, xlsx 57; `./tests/check.sh`:
  90 proyectos, 0 fallas; `./tests/api.sh` verde. `FormScope` suma después 23
  aserciones a `tests/widgets` y el ejemplo sale de `examples/`: la suite es
  11996 y `check.sh` 89 proyectos.
- **Tiempo.** El escaneo de los `.form` y la compilación no movieron los
  tiempos de la suite dentro del ruido; `bintana check tests/widgets`
  tarda 0,17 s.

## La migración de Bintana Draw (2026-11-26)

El primer programa migrado es `bintana-draw`, que ya estaba escrito antes del
feature: 108 KB en `MainForm.js`, 98 controles y 211 métodos de instancia.

| | antes | después |
|---|---|---|
| `this.<control>` en `MainForm` | 245 | 0 |
| `this.<control>` en `StencilsForm` | 25 | 0 |
| `this.` en `MainForm` | 1359 | 1114 |
| `this.` en `StencilsForm` | 52 | 27 |
| `this.` en `ConfirmForm` | 7 | 7 |

`ConfirmForm` es el borde: sus únicos controles se tocan en el `static ask`,
donde todavía no hay formulario, y siguen siendo `dialog.BtnSave`. El
`selfcheck` de Draw alcanza `MainForm` desde afuera y sigue diciendo
`fm.Canvas`; el ámbito es de los métodos de la clase, no de los que miran el
formulario desde otro objeto.

La migración fue mecánica y no encontró locales ni parámetros que taparan un
nombre de control. El único choque fue `Scroller` en `StencilsForm`, que es una
clase del runtime: pasó a `Scroll` en el `.form`, sin usos en el código. El
check ya lo reporta en el `.form` antes de correr, así que el próximo choque no
llega al loader. El `check --strict` de Draw quedó limpio y el selfcheck pasó
**629 de 629**. El
código de la app separa ahora dos cosas que antes se veían iguales: los nombres
del `.form` van desnudos, el modelo y los métodos siguen con `this.`.

## El estilo en el árbol (2026-11-26, segunda pasada 2026-11-28)

La Etapa 4 del plan se hizo sobre el código de producción, no sobre los tests:

| | referencias movidas |
|---|---|
| IDE, las 29 formas chicas | 639 |
| IDE, `MainForm` | 97 |
| `lib/` (charts, datagrid, dialog, markdown, pdfview, propertygrid, qr, report) | 157 |
| `examples/` (57 formas) | 944 |
| **total** | **1.837** |

La segunda pasada usó el compilador en vez de un patrón: `Application.FormUses`
dice en qué línea y columna un nombre desnudo es el control, y `CheckSource`
dice cuál es una escritura. Movió **36 más** que la primera había dejado
(IDE 23, `lib/` 2, `examples/` 11) y **1.813 en las aplicaciones fuera de este
repositorio**: assistant, box, los cuatro gadgets, hours, md, project, zabbix,
gastos, el ejemplo de taglib, los ejemplos de `bintana-llm` y los assets del
Skill. `bintana-draw` ya estaba migrado. El Skill `bintana-app` quedó con la
regla en `SKILL.md`, en `language-and-data.md` y en `project-forms-events.md`,
y sus assets, su walkthrough y sus ejemplos usan nombres desnudos.

- **`tests/widgets/FormScope`** conserva las dos formas a propósito: su
  self-check prueba `this.Lbl` y `Lbl` juntos, y migrarlo borraría el caso.
- **Quedan 6 referencias `this.<control>` en producción, todas en comentarios**
  que explican el orden de carga (`this.TxtFind` todavía no existe cuando el
  `.form` aplica `Text`): no son código y se leen mejor con el `this.` de la
  oración. Los tests (`tests/`) también conservan `this.`: ejercitan las dos
  formas.
- **Tres controles chocaban con nombres reservados** y el loader los rechazaba:
  `Grid` en Hours pasó a `Grid1`, `ListBox` en Project a `PnlList` y `Report`
  en Zabbix a `Rpt`, con sus handlers y sus usos desde afuera.
- `bintana check --strict` de cada proyecto, `tests/check.sh` (89) y
  `tests/run.sh` quedaron verdes después de cada etapa. De las aplicaciones,
  Hours pasó su check y su ventana (153 + 88), Draw su selfcheck (629),
  Gastos su `--selftest` (29) y Project su arnés salvo una aserción de layout
  que ya fallaba antes de la migración; el UI de Zabbix llega a 103
  aserciones y se detiene en un `Popover` que el runtime ya no tiene, también
  antes y después de la migración.

## Las trampas que encontró

Cada una costó una corrida y está en el comentario del parche:

1. **La variable oculta va en el scope del cuerpo, no en el 0 de `add_var`.**
   Una función anidada llega a la variable de la función que la contiene por
   `parent_scope_level`, que es el scope del cuerpo, y solo cae a `find_var`
   cuando ese nivel no es el scope de argumentos. Una variable en el scope 0
   era invisible: el resolver tomaba el cuerpo por el scope de argumentos y
   paraba, y el nombre quedaba como una lectura global de `undefined`.
2. **`s->form_member` se lee y se limpia al entrar a
   `js_parse_function_decl2`.** La primera versión solo lo leía; cada función
   anidada se creía el método dueño, se inicializaba su propio `<form>` con su
   propio `this` —`undefined` en una función normal— y el nombre desnudo
   fallaba dentro de la función anidada.
3. **`new` no es un nombre del formulario.** Un control es un objeto y nunca
   un constructor; el identificador después de `new` no se reescribe. La regla
   sobrevive al rechazo porque un `new` dentro de un método puede nombrar una
   clase local declarada más abajo, que el parser todavía no vio.
4. **Un nombre reservado se rechaza al cargar, no se sombrea en silencio.**
   La primera versión dejaba ganar al control salvo después de `new`; la suite
   lo desmintió con `Config` (uptime) y `Split` (widgets): un `Config.All()`
   fuera de un `new` se compilaba contra el part. El loader ahora recorre
   `children` y `components` antes de construir y falla con el nombre y el
   archivo que lo declara. Es la política del plan, y los renombres del árbol
   son su costo.
5. **El check de nombres tenía que saber del archivo del formulario.** El
   `unresolved` del proyecto avisaba "write this.Label1" sobre un uso que ahora
   es correcto. `formFile` apaga ese aviso solo en el archivo de la clase que
   tiene el `.form`; el typo sigue avisando. El pase del check compila el texto
   en el contexto de la herramienta, no en el del proyecto, así que el
   compilador del check todavía no ve el ámbito; la supresión es la mitad
   honesta hasta pasarle el mapa del proyecto.

## Lo que no hace

- **El debugger ya evalúa un nombre desnudo.** La clase del `.form` queda en el
  bytecode de la función; `JS_DebugEval` pide sus nombres al handler, lee el
  `<form>` oculto —local del método o closure de una función anidada— y los
  pasa como parámetros de la expresión, después de los nombres propios. Un
  local sigue ganando. `JS_DebugLocals` no lista los 98 controles: el panel
  muestra `this`, y la ventana inmediata entiende `Lbl.Text`.
- **La completion ya ofrece los nombres del `.form` como desnudos**, entre los
  locales y los globales (`Completion.formControls`, con el orden del
  compilador). El **rename** mueve las referencias desnudas con
  `Application.FormUses`: el compilador dice en qué línea y columna cada nombre
  es el control, y el refactor no toca un local, un estático, un constructor,
  un string ni un comentario.
- **El check sí reporta el choque**, en el `.form` y con el mismo par de
  nombres que el runtime (`Names.formReserved`, en `lib/check`), así que el
  problema se ve antes de correr. Y `Application.CheckSource(text, class,
  names)` compila el archivo del formulario **con sus nombres**: un
  `Btn = 1` o un `delete Btn` es el error del compilador en el editor, antes de
  cargar. Una declaración posterior en el mismo bloque (`Lbl.Text` antes de
  `const Lbl`) sigue siendo la mitad que el parser no puede ver.
- **Un nombre privado de un módulo también se reserva**, aunque no sea visible
  desde otro archivo: el escaneo no distingue un `const` exportado de uno que
  el archivo se guarda. Sobre-restringe un control (lo obliga a `this.Nombre`),
  no rompe código.
- **Los ítems de menú y las acciones** no se recolectan; solo `children` y
  `components`.

- **`for (Btn1 of ...)`** también se rechaza: la cabeza es una asignación en
  cada vuelta, y reemplazaría el control. `Btn1 = ...`, `Btn1++` y
  `delete Btn1` ya lo estaban.
- **El destructuring** (`[Btn1] = ...`) es el borde que queda del mismo bloque
  de solo lectura.

## Qué haría después

1. Regenerar en `bintana-docs` y `bintana-llm` las filas de `FormUses`, la
   firma nueva de `CheckSource` y el cambio del `for`.
