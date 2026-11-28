# Ámbito de formulario: los nombres del formulario en sus métodos

**Estado: adoptado (2026-11-26); segunda pasada 2026-11-28.** El feature está en
el runtime, la guía de `bintana-llm` lo enseña y el código de producción usa los
nombres desnudos. El diseño de abajo es la propuesta que se aceptó; cómo se
construyó, lo que se midió y las trampas están en
[`docs/notes/form-scope-poc.md`](docs/notes/form-scope-poc.md).

**Fecha:** 2026-11-25, PoC 2026-11-26.

**Pregunta:** ¿los controles y parts de un formulario deberían estar en el
ámbito léxico de sus métodos de instancia, para poder escribir `Btn1.Text` en
lugar de `this.Btn1.Text`?

---

## Resultado del PoC (2026-11-26)

El núcleo funciona y costó **368 líneas en el fork**, no un motor: el parser
pregunta por clase qué nombres declara su `.form`, pone el formulario en una
variable oculta `<form>` en cada método de instancia y compila un nombre desnudo
como `<form>.Nombre`. `tests/widgets`' `FormScope` prueba lectura, escritura, llamada,
control anidado, part, función anidada, arrow, local, parámetro, control en
código, `this.`, solo lectura, sin `.form`, clase anidada, constructor y
estático; `./tests/run.sh` quedó verde. La política conservadora del plan
también: un control que choca con una declaración de nivel superior del
proyecto o con un nombre del runtime se rechaza al cargar, el check lo reporta
en el `.form` antes de correr, la completion y el debugger entienden los
nombres desnudos, el rename mueve las referencias desnudas, `CheckSource`
compila el archivo del formulario con sus nombres, un `for (Btn of …)` se
rechaza como la asignación que es, dos `.form` del mismo nombre corto eligen el
hermano del archivo y los controles del árbol se renombraron. El detalle, las
medidas y lo que falta están en
[`docs/notes/form-scope-poc.md`](docs/notes/form-scope-poc.md).

## Resumen

- La decisión de usar JavaScript y QuickJS fue pragmática: no construir un
  lenguaje desde cero. No fue una promesa de aceptar toda la semántica de
  JavaScript.
- Bintana ya es un dialecto: sintaxis JS, reglas propias. El sistema de módulos
  es la prueba —`export` llega a todos los archivos sin `import`— y el plan que
  lo diseñó lo dice así: *"Standard syntax, one Bintana rule on top of it"*.
- `this.` no es una consecuencia inevitable del modelo de formularios. Es una
  consecuencia de no haber agregado un ámbito de formulario al lenguaje. El
  modelo no es JS, pero tampoco es VB6: formas como clases, componentes,
  `.form` como dato y múltiples instancias. Esas decisiones encarecen el ámbito
  de formulario; no lo hacen imposible.
- La pregunta real es si el modelo de formularios debe ser dueño también de la
  resolución de nombres, como lo es el modelo de módulos. Si la respuesta es
  sí, el ámbito de formulario es el siguiente paso natural. Si es no, `this.`
  se queda y conviene invertir en ergonomía (alias, diagnósticos, quick fixes).

---

## Lo que la aplicación necesita

Bintana se presenta como un RAD en el espíritu de Visual Basic y Gambas:
formularios dibujados, un control por nombre, handlers `Control_Event`, un
`.form` por formulario. En esa tradición, los controles están en el ámbito del
formulario:

```vb
' VB6 / Gambas
Text1.Text = "Hola"
```

En Bintana hay que escribir:

```js
this.Text1.Text = "Hola";
```

Eso no es solo ruido: es una diferencia de modelo. El formulario es el dueño de
sus controles, y el código del formulario debería poder nombrarlos como tales.

El costo del `this.` es medible. El propio IDE escribe `this.<campo>.` **1410
veces** (`docs/plans/completion-plan.md:53-54`), y aunque no todas sean
controles, el número marca el tamaño del ruido. En handlers largos, la
repetición tapa la lógica.

Además, el loader ya defiende un espacio de nombres del formulario: rechaza un
control llamado `Actions`, `Menus`, `Controls`, `DefaultButton`,
`CancelButton` o como un método (`runtime/src/bta_form.c:602-635`). Es decir,
la noción de "el formulario tiene sus nombres" ya existe en el runtime. El
ámbito de formulario solo la lleva del runtime al lenguaje.

---

## Lo que hay hoy

- El `.form` enlaza cada control con una asignación real:
  `form.Btn1 = widget` (`runtime/src/bta_form.c:630`). Ese enlace es a la vez
  el acceso de los handlers y la referencia que mantiene vivo el control.
- Un control es una **propiedad**, no un binding léxico. Un nombre desnudo se
  resuelve en el ámbito de la función; una propiedad necesita un receptor.
- En JavaScript, los campos de una clase no están en el ámbito de sus métodos:

  ```js
  class C {
      x = 1;
      f() { return x; }   // ReferenceError: x is not defined
  }
  ```

- `with (this)` no es una salida: los handlers son métodos de una clase, y el
  cuerpo de una clase es modo estricto, donde `with` es `SyntaxError`.
- `globalThis` está eliminado; publicar en el global tiene un nombre explícito,
  `Namespace()`, y no es automático.
- El IDE completa y verifica sobre `this.`; el chequeo, el rename y el debugger
  asumen un receptor.
- Los módulos ya cambiaron la resolución de nombres: un `export` llega a todos
  los archivos sin `import`, y el plan acepta que ese archivo no corre igual en
  Node o en un browser (`docs/plans/modules-plan.md:58, 109`). El precedente
  existe.

---

## El diseño

No un `with`, no controles globales. Un ámbito declarado por el `.form`, con la
forma del sistema de módulos.

### Reglas

1. **Dónde aplica.** Solo en métodos de instancia de una clase que hereda de
   `Form` o `Component`, y solo para los nombres que el `.form` declara y
   enlaza: controles, parts (`Timer`, `Connection`, `Model`, …) y los ítems de
   menú que el loader publique por nombre.

2. **Orden de resolución.** Parámetros y locales → nombres del formulario →
   ámbito del archivo/módulo → global. Un local gana siempre; para el control,
   queda `this.Btn1`.

3. **Enlace en runtime.** Un nombre desnudo del formulario se compila como una
   lectura de `this.Nombre`; una asignación, como `this.Nombre = …`; una
   llamada, como `this.Nombre(…)`. Los nombres son estáticos, tomados del
   `.form`; los valores son por instancia.

4. **Nombre ausente.** Si el `.form` declara el nombre pero la instancia no lo
   tiene, es un error de carga, no un `undefined` silencioso. Si el nombre no
   está en el `.form`, no es un nombre del formulario: se resuelve como
   cualquier otro, o es un `ReferenceError`.

5. **Colisiones.** El espacio de nombres del formulario se revisa al cargar.
   Un control que pisa un miembro de `Form` ya se rechaza. Se extiende la
   revisión a los nombres del runtime (`File`, `Timer`, `Locale`, …): se
   rechazan con un mensaje que nombra el choque. Los nombres del proyecto y de
   los módulos se advierten; la política exacta queda como pregunta abierta.

6. **Qué queda fuera.** Constructores e inicializadores de campos (los
   controles todavía no existen), métodos estáticos (`this` es la clase),
   handlers puestos con `On` (se llaman con un `this` que no es el formulario)
   y funciones sueltas o helpers fuera de la clase. Ahí se usa `this.`.

7. **Controles creados en código.** `this.Btn = new Button()` es una propiedad,
   no un nombre del `.form`; no entra en el ámbito. Se accede con `this.Btn`.
   Es la misma distinción que en VB: los controles del diseñador están
   declarados; los que crea el código son variables.

8. **Componentes y herencia.** Cada `.form` define el ámbito de su clase. Una
   subclase con su propio `.form` tiene sus propios nombres; una subclase sin
   `.form` no tiene nombres de formulario (el `.form` es la declaración, no se
   hereda). El host ve un componente como una propiedad; los métodos del
   componente ven sus propios controles.

9. **`this.` sigue existiendo.** `this.Btn1` siempre funciona y es la salida
   para desambiguar. `this` sigue siendo el formulario; `this.Close()`,
   `this.Show()`, etc. no cambian.

10. **El `.form` en el momento de la carga es la declaración.** Un control
    agregado después, en código, es una propiedad. Si el `.form` cambia en
    runtime, el ámbito de la clase no se reescribe; el IDE reinicia la preview
    y el diseñador no ejecuta el formulario.

### Ejemplos

Antes:

```js
Form_Open() {
    this.Btn1.Text = "Guardar";
    this.Btn1.Enabled = this.Chk1.Checked;
    this.Lbl1.Text = this.Txt1.Text;
}
```

Después:

```js
Form_Open() {
    Btn1.Text = "Guardar";
    Btn1.Enabled = Chk1.Checked;
    Lbl1.Text = Txt1.Text;
}
```

Un local gana:

```js
Form_Open() {
    const Btn1 = this.Btn1;   // el local gana; el control sigue siendo this.Btn1
    Btn1.Text = "Guardar";
}
```

Un control creado en código no entra:

```js
Form_Open() {
    this.Extra = new Button();   // no está en el .form: se usa this.Extra
    this.Extra.Text = "Más";
    this.Add(this.Extra);
}
```

Un componente ve sus propios controles:

```js
class About extends Component {
    Form_Open() {
        LblVersion.Text = Application.Version;   // el .form de About
    }
}
```

Un handler `On` no tiene ámbito de formulario; usa una arrow que capture `this`:

```js
Form_Open() {
    Btn1.On("Click", () => Btn1.Text = "Hecho");   // la arrow hereda el ámbito
}
```

---

## Precedencia y colisiones

| Caso | Resultado |
|---|---|
| Un parámetro o local con el mismo nombre | Gana el local |
| Un `import` con el mismo nombre | Gana el import (binding léxico) |
| Una declaración de nivel de archivo con el mismo nombre | Gana la declaración del archivo |
| Un global del runtime (`File`, `Timer`, …) | Se rechaza el control al cargar (recomendado) |
| Un nombre exportado por un módulo o una clase del proyecto | Se advierte; decidir si gana el formulario o el nombre externo |
| Un miembro de `Form` (`Close`, `Actions`, `Controls`, …) | Ya se rechaza hoy |
| `this.Nombre` | Siempre la propiedad del formulario |

La parte difícil es la fila de los nombres del proyecto. Si un formulario tiene
un control `Customer` y el proyecto tiene una clase `Customer`, el control
tapa la clase dentro de los métodos del formulario. Eso puede ser intencional
o un error. Las opciones son:

- rechazar el control al cargar, como se hace con los nombres del runtime;
- permitirlo y advertir en el IDE;
- definir que el nombre externo gana y exigir `this.Customer` para el control.

La recomendación es empezar conservador: rechazar los nombres del runtime,
advertir los del proyecto y documentar que `this.` desambigua. Así el feature
no rompe proyectos existentes de entrada.

---

## Implementación

### A. Dos fases de carga + ámbito estático (recomendada si se avanza)

Antes de compilar un archivo, leer los `.form` del proyecto y construir un mapa
`clase → nombres`. Compilar cada clase de formulario con ese ámbito: el
compilador conoce los nombres y emite `this.Nombre`; el chequeo de nombres es
en tiempo de carga.

- **Pro:** errores en la carga, sin transformar el fuente, el IDE/`check`/el
  debugger conocen los mismos nombres, no hay build step (lo hace el runtime al
  cargar).
- **Contra:** cambia el orden de arranque; hay que resolver forms de módulos y
  librerías; una clase sin `.form` no tiene nombres; hace falta un pase de
  compilador o un patch del fork; el debugger necesita un ámbito nuevo.

### B. Lookup dinámico + chequeo estático

Compilar cualquier nombre libre de un método de formulario como un lookup al
formulario; en runtime, si `this` tiene la propiedad, se usa; si no, se sigue
al ámbito externo o se lanza un `ReferenceError`. El IDE y `check` validan
contra el `.form`.

- **Pro:** no cambia el orden de carga; compilador más simple.
- **Contra:** un typo puede ser un error de runtime; la precedencia es
  dinámica; hay que saber qué métodos son de formulario; cuesta un lookup por
  nombre (medir).

### C. Transformación de fuente en el loader

Reescribir los identificadores libres a `this.Nombre` antes de compilar.

- **Pro:** no requiere patch del motor.
- **Contra:** hace falta un análisis de ámbitos completo para no pisar locals;
  el debugger y `CheckSource` tienen que aplicar la misma transformación; el
  fuente que ves no es el que corre; las columnas se mueven. Último recurso.

### D. Descartadas

- **Globales** (`globalThis.Btn1 = widget`): colisiones entre formularios e
  instancias, controles vivos hasta el fin del proceso, componentes
  imposibles, `globalThis` ya eliminado.
- **`with (this)`**: modo estricto en cuerpos de clase, ámbito dinámico, typos
  silenciosos.
- **Codegen de campos**: en JavaScript, aunque el `.form` generara
  `Btn1 = null;` en la clase, `Btn1` seguiría sin estar en el ámbito del
  método. Los campos de JS no son bindings. No alcanza.
- **Solo alias**: `const { Btn1, Btn2 } = this;` es la alternativa barata, pero
  no es el modelo: es una declaración por handler, sin completion ni chequeo
  de nombres desnudos.

---

## Etapas

### Etapa 0 — spike, sin cambios conservados

En una rama, medir y tirar:

1. **Demanda.** Contar `this.<nombre>.` en `ide/forms`, `examples`, `lib`, y
   separar los que son controles de los que son métodos/campos. Estimar
   cuántos `this.` desaparecerían.
2. **Colisiones.** Contar nombres de `.form` que chocan con globals del
   runtime, exports de módulos y declaraciones de archivo. Si son muchos, el
   feature es más caro de lo que parece.
3. **Compilador.** ¿Puede QuickJS compilar un método con un ámbito inyectado
   desde C? ¿El debugger lo ve? ¿`Application.Symbols` y la completion pueden
   leerlo? Prototipar una sola form (`examples/hello/Form1`).
4. **Carga.** Medir el costo de leer los `.form` antes de los `.js`; ver si
   funciona con módulos, librerías, componentes y forms sin `.form`.
5. **Performance.** Medir un handler caliente con `this.` contra el lookup de
   formulario. Si la diferencia es visible, el feature no paga.
6. **Debugger.** ¿Qué muestra `JS_DebugLocals`/`JS_DebugEval` con un ámbito de
   formulario? ¿Hay que agregar un tipo de ámbito?

Si cualquiera de 3, 4 o 6 falla, el plan se reescribe. Si 1 y 2 muestran poca
demanda o demasiadas colisiones, se rechaza.

### Etapa 1 — ámbito para una form

Compilador/loader con el ámbito estático; una form de ejemplo; tests de:
lectura, asignación, llamada, local que gana, `this.` que sigue funcionando,
componente, control en código, form sin `.form`, método estático, constructor,
handler `On`.

### Etapa 2 — IDE, `check` y debugger

Completion de nombres desnudos, diagnóstico de colisiones, quick fix
`this.Nombre`, ámbito en el debugger, `Application.CheckSource` con el `.form`.

### Etapa 3 — documentación y suite

`bintana-llm` (`llm/language.md`), `bintana-docs` (la página de `Form`), el
README si corresponde, y los tests del suite. La regla nueva se escribe una
vez, en el lugar donde se lee.

### Etapa 4 — estilo (hecha)

El IDE (736 referencias), `lib/` (157) y `examples/` (944) usan nombres
desnudos para los controles; `tests/widgets`' `FormScope` y los tests conservan las dos
formas a propósito. Una segunda pasada (2026-11-28) movió 36 más que la
primera había dejado (IDE 23, `lib/` 2, `examples/` 11) y 1.813 en las
aplicaciones fuera de este repositorio. Quedan 6 referencias `this.<control>`,
todas en comentarios que explican el orden de carga. El feature es aditivo:
`this.` sigue funcionando, así que la migración no era obligatoria.

---

## Qué compra

- Fidelidad al modelo VB/Gambas: el formulario es el dueño de sus nombres.
- Menos ruido en handlers largos.
- Un solo idioma RAD para quien viene de VB, Gambas, C#, Java o Delphi.
- El diseñador y el código se sienten una sola cosa: el `.form` declara, el
  método usa.
- Completa una idea que el loader ya tiene: el espacio de nombres del
  formulario.
- Una regla más simple para el LLM y para la documentación: "los nombres del
  `.form` están en el ámbito de los métodos del formulario".

## Qué cuesta

- Un ámbito más en el lenguaje: local → formulario → archivo/módulo → global.
- Semántica dependiente del contexto: una clase es "form" si hereda de `Form`
  o `Component` y tiene `.form`.
- Reglas de precedencia y colisión que hoy no existen.
- Trabajo en compilador, loader, IDE, `check`, debugger y tests.
- Documentación en `bintana-llm` y `bintana-docs`; el README tendría que decir
  "sintaxis JavaScript estándar, con reglas de Bintana" en lugar de "plain
  modern JavaScript".
- Dos caminos de acceso (`Btn1` y `this.Btn1`) que pueden derivar en estilos
  mezclados.
- Un patch del fork o un pase de compilador que hay que mantener.
- Performance: un lookup por nombre libre; medir antes de afirmar que no se
  nota.

---

## Alternativas

- **Alias local.** `const { Btn1, Btn2 } = this;` al principio del handler.
  Funciona hoy, no toca el lenguaje, pero no es el modelo y no da completion
  ni chequeo de nombres desnudos.
- **Diagnóstico + quick fix.** Que `check` y el IDE avisen "`Btn1` es un
  control; ¿quisiste decir `this.Btn1`?" y ofrezcan el cambio. Es el
  experimento barato: mide la demanda antes de pagar el lenguaje.
- **`Form.Get("Btn1")`.** Explícito, dinámico, no menos typing; no cambia la
  resolución de nombres.
- **No cambiar nada.** `this.` como la costura entre el modelo VB y el lenguaje
  JS. Es la opción correcta si Bintana se define como framework, no como
  lenguaje.

---

## Preguntas abiertas

1. ¿El ámbito incluye solo controles/parts, o también los métodos y propiedades
   del formulario (`Close()`, `Show()`, `Controls`)? VB incluye todo; el loader
   ya reserva los nombres de `Form`, lo que sugiere que la respuesta podría ser
   sí. Empezar solo por controles/parts es más chico y más seguro.
2. ¿Qué pasa con un control que choca con un nombre del proyecto o de un
   módulo? ¿Rechazo, advertencia o el formulario gana?
3. ¿Un control con el mismo nombre que un global del runtime se rechaza al
   cargar? ¿Rompe proyectos existentes? ¿Hay migración?
4. ¿La subclase de un formulario hereda los nombres del `.form` de la base?
   La recomendación es no: el `.form` es la declaración de la clase.
5. ¿Los ítems de menú y las acciones entran? El loader publica algunos por
   nombre; si entran, la regla es "todo lo que el `.form` enlaza por nombre".
6. ¿Qué pasa con `delete Btn1`, `typeof Btn1` y `Btn1++`? ¿Se compilan como
   operaciones de propiedad? ¿Se rechazan?
7. ¿Las arrows heredan el ámbito y las funciones normales no? Es lo natural,
   pero hay que documentarlo y testearlo.
8. ¿Qué pasa si un método se extrae y se llama sin receptor? El ámbito depende
   de `this`; se rompe igual que hoy con `this.`.
9. ¿El `.form` puede cambiar en runtime? El ámbito es el de la carga; un
   control nuevo se usa con `this.`.
10. ¿Qué umbral de performance y de patch hace que el feature no valga la
    pena?

---

## Recomendación

Esto es una decisión de lenguaje, no un parche de runtime. No implementarlo con
globales ni con `with`.

Si la identidad del proyecto es **un lenguaje RAD con sintaxis JS** —y el plan
de módulos sugiere que sí—, el ámbito de formulario es la extensión natural
después de módulos: completa el espacio de nombres del formulario y elimina la
última fuga de la semántica de clases de JS hacia el modelo. Si la identidad es
**un framework RAD sobre JS**, `this.` es la frontera y se queda.

Antes de comprometer el cambio, hacer la Etapa 0 y un prototipo de una sola
form. El criterio de go/no-go:

- el código se lee claramente mejor, no solo más corto;
- el patch del compilador/loader está acotado y el debugger lo soporta;
- las colisiones son raras o tienen una política clara;
- la performance no se nota;
- la regla se puede escribir en un párrafo y el IDE/LLM la pueden enseñar.

Si alguna falla, no se hace: se agrega el diagnóstico barato y se sigue con
`this.`.

---

## Apéndice: la regla, si se adopta

> Dentro de un método de instancia de un formulario o componente, los nombres
> que declara el `.form` están en el ámbito: escribí `Btn1.Text`, no
> `this.Btn1.Text`. Los locales y parámetros ganan; `this.` es para el
> formulario mismo, para los controles que creás en código y para todo lo que
> no está en el `.form`. Constructores, métodos estáticos, inicializadores de
> campos y handlers `On` no tienen ámbito de formulario.

Eso es todo lo que un autor tendría que aprender. Si la regla no se puede
decir en un párrafo, no está lista.
