"use strict";

/* A task that never reaches `Run`: its constructor does not return in the
 * worker, which is where a stop lands when the class is slow to load.  Only
 * there, since the program builds the object too. */
class LoadingTask extends Task {
    constructor() {
        super();
        while (Runtime.Worker) { /* the interrupt ends it */ }
    }

    Run() {
        return "ran";
    }
}
