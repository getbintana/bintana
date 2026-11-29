"use strict";
/*
 * Another application, for tests/windowing/app to be behind: a window of a
 * process of its own, which no form of that application can stand in for --
 * a second form of the same application is what `Application.ActiveForm()`
 * then answers with. It goes away by itself.
 */
class Other extends Form {
    Form_Open() {
        Timer.After(6000, () => Application.Quit());
    }
}
