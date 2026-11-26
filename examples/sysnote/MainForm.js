export class MainForm extends Form {
    BtnWrite_Click() {
        if (!Privilege.CanElevate) {
            LblStatus.Text = "This system has no way to ask.";
            return;
        }

        const note = TxtNote.Text.trim();
        if (!note) {
            LblStatus.Text = "Write something first.";
            return;
        }

        BtnWrite.Enabled = false;
        LblStatus.Text = "Waiting for permission...";
        this.job = Privilege.Run("tools/write-note", [note], {},
            (line) => Log.Append(`${line}\n`),
            (code) => {
                this.job = null;
                BtnWrite.Enabled = true;
                LblStatus.Text = code === 0
                    ? "Written."
                    : `Failed (${code}).`;
            });
    }

    Form_Close() {
        if (this.job) this.job.Stop();
    }
}
