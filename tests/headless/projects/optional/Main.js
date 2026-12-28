/* A library the project does not carry is a capability it can do without; a
 * `?` in `uses` says so.  The one that is there loads as usual, and
 * `Runtime.Uses` answers what the run really loaded.  A file that needs it by
 * an import -- a task's has no other way -- says the same of the import. */
import optional { Greeting } from "greeting";
import optional { Nowhere } from "nowhere";

export function Main() {
    Console.WriteLine(Greeting.Of("optional"));
    Console.WriteLine(`libraries: ${Runtime.Uses().length}, nowhere: ${typeof Nowhere}`);
}
