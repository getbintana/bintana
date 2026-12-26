# Examples

<!-- Written by tools/examples.sh from tour.json and each project.btp's
     description. Edit those, then run the tool; tests/api.sh fails while
     this page is not what they say. -->

Every folder here is a project. Read them in the order below: each chapter
starts with what is basic and ends with what is advanced, and every example
says in its own files why it is written the way it is.

- In the IDE, **File › Open an example** copies one into your projects
  folder and opens the copy, so the original stays as it is.
- From a terminal, `bintana <folder>` runs it, and `bintana ide <folder>`
  opens it in the IDE. A *console* example has no window and takes its
  arguments on the command line.

## 1. Getting started

Small applications drawn in the designer: a form, its handlers wired by name, a layout that survives a resize. Read them in this order.

| example | level | what it shows |
|---|---|---|
| [hello](hello/) | basic | The place to start: a form drawn in the designer, a handler wired by its name, a layout that survives a resize, and a component of the project's own. |
| [calculator](calculator/) | basic | A calculator whose answers are right: Decimal does the arithmetic, so 0.1 + 0.2 is 0.3, and every key on the keyboard is the shortcut of its button. |
| [todo](todo/) | basic | A list of check boxes: the tick lives in your data, the strike-through is markup, and each row drops its options from a popover |
| [stopwatch](stopwatch/) | basic | How long something took: the forward-only clock, and why counting ticks is the wrong answer |
| [contacts](contacts/) | basic | A phone book in the order this desktop puts names in, and found without the accents typed |

## 2. Controls and forms

Every control there is, a window with a menu bar and commands, then the ones you make: components built out of ordinary controls, a subclass the designer still draws, what translation does to a layout, and cards dragged between columns.

| example | level | what it shows |
|---|---|---|
| [factory](factory/) | basic | Every widget this runtime has, in the configurations it is used in, on a tab per family -- and a property grid that edits any of them live |
| [notify](notify/) | basic | Toast and Overlay: a message over the window that goes by itself, and a spinner over the work |
| [editor](editor/) | intermediate | A text editor the classic way: a menu bar, commands shared by the menu, the toolbar and the keys, a SourceEditor, recent files, find and replace, spell and grammar checks with a spelling-language choice, and nothing lost on close |
| [composites](composites/) | intermediate | The fields a form keeps needing that are not controls: an editable combo, a rich select and a tag field, each built out of ordinary ones |
| [subclass](subclass/) | intermediate | A ListBox with a behaviour of its own, and the designer that draws it as the ListBox it extends |
| [i18n](i18n/) | intermediate | What translation does to a layout, measured rather than eyeballed. |
| [kanban](kanban/) | advanced | A kanban board: columns you arrange, cards you drag, and a file that keeps them |

## 3. Data and records

Records, exact money and tables: a form bound to a record, a sign-up checked step by step, a sheet edited in its cells, a grid over a year of sales, SQLite by hand and a database server through ODBC.

| example | level | what it shows |
|---|---|---|
| [bound](bound/) | intermediate | A form that edits a record: the shape in a file, a control per field, and the loop gone |
| [wizard](wizard/) | intermediate | A sign-up in steps: a Record says what each field accepts, the form is bound to it, each step is checked before the next, and every refusal is said beside the field it is about |
| [quote](quote/) | intermediate | A quote: Record declares the shape once, Decimal keeps the money exact, and Split hands out the remainder |
| [table](table/) | intermediate | TableView, three ways: rows it holds, rows it does not, and rows that nest |
| [plan](plan/) | intermediate | A task sheet edited in its cells: a number, a date, a tick, a list and a dialog, and the phases' rows shut where their values are their tasks' |
| [sales](sales/) | intermediate | lib/datagrid over a year of sales: frozen columns, exact totals, sorting, a filter, and rows to and from a spreadsheet |
| [clients](clients/) | advanced | A screen over a sqlite table, written by hand to measure what a declared binding would be worth -- and exported to Excel, which is what Zip.Create is for |
| [invoices](invoices/) | advanced | Invoices on a database server through ODBC: three Models on one Connection, an invoice and its lines in one Transaction, exact totals, and the list as a Cursor |

## 4. Files and documents

Folders, text, pictures and documents: a directory listed and filtered, a filter on the command line, notes that are never lost, Markdown, a banded report to PDF, a PDF read, searched and protected, a report from the command line, and a spreadsheet read out of its zip.

| example | level | what it shows |
|---|---|---|
| [files](files/) | basic | A directory listed into a RowList, and filtered without rebuilding a row |
| [viewer](viewer/) | basic | A folder of images, shown one at a time: fit, zoom and pan -- and the picture as a Bitmap, turned, mirrored, cropped and saved, with a strip of thumbnails |
| [tally](tally/) | basic, console | A filter on the command line: the words most used in what is piped in or in the files named, with Console reading stdin, a progress line, and bars and colour only for a person at a terminal |
| [notes](notes/) | intermediate | A folder of notes: the file name is the title, and nothing is ever lost |
| [markdown](markdown/) | intermediate | A Markdown reader: a document drawn at a readable measure, its headings as a table of contents, and the whole thing out as one PDF |
| [report](report/) | intermediate | A banded report: the Crystal Reports model, grouped and totalled, with a masthead, rows that grow, and the whole document out as one PDF |
| [pdf](pdf/) | intermediate | A PDF read and protected: PdfView shows its pages, PdfDocument answers its text, metadata and signatures, a search finds the page, and Encrypt writes a copy that wants a password |
| [ledger](ledger/) | intermediate, console | A console report from a CSV: grouped totals, a chart and a PDF, with no display |
| [sheets](sheets/) | advanced | Open an .xlsx: the xlsx library reads it in a Task, off the window's thread, and a table that holds nothing asks for each cell it draws |

## 5. Drawing

A Painter on a DrawingArea: a clock, three games -- one of them in real time on the keyboard -- charts and QR codes from the shipped libraries, a vector editor, a map, and a minimal canvas an agent draws through MCP.

| example | level | what it shows |
|---|---|---|
| [clock](clock/) | basic | A desk clock: a window of only its contents, drawn, moved by dragging it -- and the time in other cities, with Zone doing the arithmetic |
| [qr](qr/) | basic | QR codes from the qr library: any text, its version, mode and mask, and the symbol to the clipboard, a PNG or an SVG |
| [drawing](drawing/) | intermediate | The drawing surface: a sparkline, a gauge and a pie, and what a Painter costs |
| [tictactoe](tictactoe/) | intermediate | A board drawn in a DrawingArea: the frame, the pointer, a mark that grows on a timer, the theme's own colours, and a chime on a win |
| [flood](flood/) | intermediate | Flood-It: the whole board flooded from the top-left corner before the moves run out -- the game in one plain class, the form drawing it and nothing else |
| [catch](catch/) | intermediate | A game in real time: a basket on the arrow keys catches the rain and dodges the hail -- a loop on a Timer measured by a Stopwatch, keys held down, and a pause when the window loses the focus |
| [charts](charts/) | intermediate | Charts from the shipped library: five shapes, a measured axis, 21 600 readings |
| [vector](vector/) | advanced | A vector graphics editor: a resizable sheet of records, each path selectable and editable, with pencil, eraser, line, rectangle, ellipse, bucket and marquee as icon buttons, a colour with opacity, undo and redo, and a selection copied to the clipboard or a PNG |
| [gpx](gpx/) | advanced | A real marathon over cached OpenStreetMap tiles: hover the line for the mark, Save writes around the watch's extensions, and the file is checked against the GPX 1.1 schema |
| [mcp-paint](mcp-paint/) | advanced | A canvas of points, lines, arrows and text: ask an agent for a sketch or a technical plan and watch it draw |

## 6. Time, threads and the desktop

Dates and timers, the tray and notifications, secrets kept encrypted with their key in the desktop's keyring, other programs run and an entry in the menu, work done on threads of its own with a Stop that means it, and a helper run with an administrator's permission.

| example | level | what it shows |
|---|---|---|
| [agenda](agenda/) | intermediate | A day at a time: Day for the arithmetic a calendar date needs, and Locale for the sentence that names it |
| [pomodoro](pomodoro/) | intermediate | A Pomodoro timer whose window is only settings: it goes to the tray when started, and tells you each change of phase with a notification |
| [vault](vault/) | intermediate | Passwords kept encrypted: Cipher seals the file, Random makes the key and the passwords, Keyring keeps the key, and a copied password leaves the clipboard by itself |
| [launcher](launcher/) | intermediate | Other programs, run three ways: Exec into a log line by line, Terminal on a real pty for the ones you type into, Exec.Wait for an answer now -- and the example put in the desktop's menu with Desktop.Entries |
| [backup](backup/) | intermediate | Gzip a folder in a thread of its own, read every copy back to prove it, and tell the user from the desktop when it is done |
| [usage](usage/) | advanced | What is taking up the space: Tasks measuring folders in parallel, with a Stop that means it, and the work marked for Sysprof with Profile |
| [downloads](downloads/) | advanced | Several downloads at once, each in a thread of its own and written to disk as it arrives, with its progress: a ✕ stops one, a stall ends one, and Cancel all stops every download sharing the token |
| [sysnote](sysnote/) | advanced | A note written where only an administrator may write: Privilege.Run asks the system for permission to run one declared helper. |

## 7. Network

HTTP as a client and as a server, from a window and from the console: a login kept in a cookie, sites polled on a timer, feeds, signed webhooks, a chat on the local network with no server, and a live dashboard.

| example | level | what it shows |
|---|---|---|
| [jokes](jokes/) | basic | Http on a window: async jokes from JokeAPI, cancelled on close |
| [http](http/) | intermediate, console | Both ends of HTTP in one console program: Http.Server answers a small API and its own files, and a client of its own logs in, keeps the cookie and uses every verb |
| [uptime](uptime/) | intermediate | Every 30 s, ask a list of URLs and keep what came back |
| [feeds](feeds/) | intermediate | RSS and Atom on a window: one list over two shapes, and what the shape could not take counted rather than hidden |
| [webhook](webhook/) | intermediate, console | A signed webhook: Hash.Hmac signs it, Hash.Verify checks it, Random makes the secret and the delivery id, and six deliveries show what each check is for |
| [chat](chat/) | intermediate | A chat on the local network with no server: UdpSocket broadcasts who is here, ServerSocket and Socket carry the lines, and Network says what the machine reaches |
| [dash](dash/) | advanced, console | A live web dashboard served by Http.Server, with WebSocket updates and an action back |

## 8. Sound and video

Video and sound played, a file converted with no display, and the microphone and the camera through the elements API.

| example | level | what it shows |
|---|---|---|
| [video](video/) | basic | Video and AudioPlayer against lorem.video: clips, a live HLS stream, and an audio-only cue |
| [convert](convert/) | intermediate, console | A media file into another audio format from the command line -- ffmpeg -i in.flac out.mp3 -- through lib/media, with no display |
| [recorder](recorder/) | advanced | The microphone to a WAV file and back, built by hand with Media.Element: build by name, connect, subscribe -- to eos, and to the level messages the meter is arithmetic on -- and Eos, which is what makes the header true, and the header is what answers how long the recording runs |
| [camera](camera/) | advanced | A camera in a form: Media.Devices to list and choose it, a pipeline of its Element shown through Video.Attach, a photograph with Save, and a recording with sound through a tee -- the shape of Windows.Media.Capture, built from the elements API |

## 9. Extending Bintana

When the runtime has not got it: a library of the project's own in lib/, and a native half for it in C, which the library works without.

| example | level | what it shows |
|---|---|---|
| [extend](extend/) | advanced | A library of the project's own in lib/, with a native half in C it does not need: Fuzzy finds the API name you misspelled, in JavaScript, and faster when fuzzy.so is built beside it |
