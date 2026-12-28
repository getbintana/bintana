/* Methods that look like handlers: the ones nobody raises and nobody calls are
 * said, and the ones the program calls are the program's. */
class F extends Base {
    Form_Open() {
        this.Form_Fill();
        this.T_Refill();
        const by = "T_Named";
        this[by]();
    }
    Form_Fill() { }
    T_Refill() { }
    T_Named() { }
    T_FromOutside() { }
    Clock_Tick() { }

    Form_Load() { }
    T_Clik() { }
    Clock_Tik() { }
    Gone_Tick() { }
    MnuSave_Clik() { }
    /* this.ActDel_Click() in a comment is no call. */
    ActDel_Click() { }
}
