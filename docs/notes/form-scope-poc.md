# El ámbito de formulario, construido

**Estado: prueba de concepto, 2026-11-26.** No es todavía el feature que el
plan describe al final: es la pieza más chica de punta a punta que contesta sus
preguntas con código y medidas. El diseño y las alternativas están en
[`form-scope-plan.md`](../../form-scope-plan.md).

## Qué corre

`examples/formscope` es un formulario real, con cinco controles, un panel
anidado y un `Timer` como part. Sus métodos escriben los nombres del `.form`
desnudos:

```js
Form_Open() {
    Txt.Text = "hola";
    Lbl.Text  = Txt.Text;
    LblInner.Text = "adentro";
    Clock.Delay = 5000;
}
```

El ejemplo se prueba a sí mismo y sale con 0 o 1:

```sh
./build/bintana check examples/formscope     # el proyecto, sin ventana
./tests/try.sh examples/formscope            # la ventana, en un Xvfb
```

Los casos que afirma, todos con el compilador de verdad y el formulario
cargado:

| caso | qué prueba |
|---|---|
| lectura y escritura | `Txt.Text` y `Lbl.Text` |
| asignación compuesta | `Lbl.Text += "!"` |
| llamada | `Btn.EventNames()` y `Btn.SetFocus()` |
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
  arma `clase → nombres`. Un `.form` roto se saltea: el loader lo reporta
  cuando se usa. `bta_form_scope_clear` saca el handler antes del contexto.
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
- **Un nombre del runtime gana.** `Split` en `WidgetsForm` y `Message` en
  `GitForm` son controles que también son nombres del runtime. Hasta hacer los
  renombres que el plan recomienda, el mapa los omite: el control sigue siendo
  `this.Split`, y `new Split()` sigue siendo la clase. Es el "el nombre externo
  gana" de la tabla del plan, no el rechazo al cargar.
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
- **Suite.** `./tests/run.sh` verde: ide 3988, widgets 7088, markdown 172,
  qr 120, report 265, smoke 209, xlsx 57. `./tests/check.sh`: 90 proyectos,
  0 fallas. `./tests/api.sh` verde. El ejemplo suma `check` y una corrida de
  `try.sh`, no una aserción de la suite.
- **Tiempo.** El escaneo de los `.form` y la compilación no movieron los
  tiempos de la suite dentro del ruido; `bintana check examples/formscope`
  tarda 0,17 s.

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
3. **`new` no es un nombre del formulario.** La excepción se descubrió con la
   suite: `Config` y `Split` son controles y también clases. Un control no es
   constructor; el identificador después de `new` no se reescribe, y eso
   preserva el código existente sin renombrar nada.
4. **Un nombre del runtime gana antes que un control.** Es la misma familia que
   la anterior, y la política que el plan deja abierta. Sin el filtro,
   `Split` (runtime) tapa el control y `new Split()` deja de ser la clase.
5. **El check de nombres tenía que saber del archivo del formulario.** El
   `unresolved` del proyecto avisaba "write this.Label1" sobre un uso que ahora
   es correcto. `formFile` apaga ese aviso solo en el archivo de la clase que
   tiene el `.form`; el typo sigue avisando. El pase del check compila el texto
   en el contexto de la herramienta, no en el del proyecto, así que el
   compilador del check todavía no ve el ámbito; la supresión es la mitad
   honesta hasta pasarle el mapa del proyecto.

## Lo que no hace

- **El debugger no evalúa un nombre desnudo.** `JS_DebugLocals` esconde
  `<form>` y `JS_DebugEval` no agrega `Btn1` a la función sintética; la ventana
  inmediata sigue necesitando `this.Btn1`. Es Etapa 2.
- **La completion y el rename no conocen el ámbito.** El compilador sí; el IDE
  todavía no.
- **El check y `CheckSource` compilan el texto del proyecto en el contexto de
  la herramienta**, no con el mapa del proyecto. La supresión de arriba evita
  el falso positivo, pero un `Btn = 1` en el proyecto no lo reporta el check
  hasta que se le pase el mapa.
- **La precedencia completa del plan.** Un `new` está cubierto; una
  declaración de nivel de archivo usada como valor (`Config.Table`), un
  `import` con el mismo nombre y una declaración posterior en el mismo bloque
  todavía no. El conjunto reservado del proyecto es Etapa 2.
- **Los ítems de menú y las acciones** no se recolectan; solo `children` y
  `components`.
- **Los nombres calificados.** Un `.form` con `"class": "Gadgets.Stepper"` se
  indexa también por `Stepper`, porque el parser conoce la clase por el nombre
  que declara y no por el namespace del archivo. Dos clases con el mismo nombre
  corto en namespaces distintos comparten la entrada; el árbol tiene ese caso
  en `tests/widgets/Gadgets`, y no lo expone porque ninguna de las dos usa
  nombres desnudos. El namespace del archivo es la mitad que falta.
- **`for (Btn1 of ...)`** no se rechaza; sí `Btn1 = ...`, `Btn1++` y
  `delete Btn1`.
- **Una asignación directa a un nombre del formulario en un `for`/destructuring**
  es el borde que queda del mismo bloque de solo lectura.

## Qué haría después

1. Etapa 2 del plan: completion, rename, debugger y `CheckSource` con el mapa
   del proyecto.
2. El conjunto reservado de declaraciones del proyecto, con la precedencia de
   la tabla del plan, y el aviso para el control que choca.
3. Los renombres de los dos controles del runtime (`Message` en `GitForm`,
   `Split` en `WidgetsForm`) y entonces sí el rechazo al cargar, como
   recomienda el plan.
4. La decisión de estilo: migrar los ejemplos y el IDE a nombres desnudos o
   dejar `this.`.
