/*
 * Agent access: the control port, from the menu instead of only from the
 * command line, and in sight while it is on.
 *
 * `--control` was the only way in, and once in, the person saw one line in
 * Output and nothing else: not the token a client needs, not how to revoke it,
 * not what the agent was doing. This window is that half. The check box starts
 * and stops the port (`MainForm.startControl`/`stopControl`); the port number
 * is remembered, **whether it is on is not** -- each session starts with the
 * port closed unless `--control` asked for it, because a door left open by a
 * click last week is not a decision made today.
 *
 * **It is not modal.** The person keeps working, and watches: the list at the
 * bottom is what the agent did, newest first, filled again by
 * `MainForm.agentChanged` after every call. Every call that changes something
 * is also a line in Output, which stays when this window is closed.
 *
 * **A new token revokes the old one at once**: the file is replaced and a
 * running port is restarted on the same port number with the new token, so a
 * client still holding the old one gets 401 from then on.
 *
 * **The token can be turned off**, for a client that cannot send a header:
 * then any program on this computer can drive the IDE, and the window says
 * so. A web page still cannot -- the `Origin` and `Host` checks are the
 * library's and do not depend on the token. It is on unless unticked, and
 * the choice is remembered (`ControlPort.requireToken`).
 */
"use strict";

export class AgentForm extends Form {

    /*
     * AgentForm.open(ide)
     *
     * One window per IDE: a second open brings the first forward. Answers the
     * dialog, which `tests/ide` drives.
     */
    static open(ide) {
        if (ide.agentForm) {
            ide.agentForm.fill();
            ide.agentForm.Show();
            return ide.agentForm;
        }
        const dlg = new AgentForm();
        dlg.ide = ide;
        ide.agentForm = dlg;
        dlg.SpnAgentPort.Value = Settings.Get(AgentForm.portKey, 7333);
        dlg.fill();
        dlg.Show();
        dlg.ChkAgent.SetFocus();
        return dlg;
    }

    /* Where the port number is remembered. */
    static get portKey() { return "control.port"; }

    /* Everything the window says, read again from the port as it is now. */
    fill() {
        const port     = this.ide.controlPort;
        const on       = !!(port && port.address);
        const required = ControlPort.requireToken;
        const token    = on ? port.secret : "";

        this.filling = true;
        ChkAgent.Active      = on;
        ChkAgentToken.Active = required;
        this.filling = false;
        SpnAgentPort.Enabled = !on;

        LblAgentState.Text = !on
            ? Locale.Text("Not listening. The port opens when the box is ticked, until it is unticked or the IDE closes.")
            : token
                ? Locale.Text("Listening. Every call that changes something is also written to Output.")
                : Locale.Text("Listening with no token: any program on this computer can drive this IDE; a web page still cannot.");
        TxtAgentUrl.Text   = on ? port.address : "";
        TxtAgentToken.Text = token;
        BtnAgentCopyUrl.Enabled    = on;
        BtnAgentCopyToken.Enabled  = token !== "";
        BtnAgentNewToken.Enabled   = required;
        BtnAgentCopyConfig.Enabled = on;
        TxtAgentConfig.Text = on ? AgentForm.clientConfig(port.address, token) : "";

        const activity = port ? port.activity : [];
        LstAgentActivity.Items = activity.length
            ? activity.slice().reverse().map((a) => a.Line)
            : [Locale.Text("Nothing yet.")];
    }

    /* What a client's configuration says to reach this port: OpenCode's
     * shape, which the others resemble -- a remote server, its URL and the
     * header. */
    static clientConfig(url, token) {
        const server = { type: "remote", url: url };
        if (token) server.headers = { Authorization: `Bearer ${token}` };
        server.enabled = true;
        return JSON.stringify({ mcp: { bintana_ide: server } }, null, 2);
    }

    ChkAgent_Click() {
        if (this.filling) return;
        if (ChkAgent.Active) {
            Settings.Set(AgentForm.portKey, SpnAgentPort.Value);
            this.ide.startControl(String(SpnAgentPort.Value));
        } else {
            this.ide.stopControl();
        }
        this.fill();
    }

    /* Whether a client must send the token. Remembered, and applied at once:
     * an open port starts again on the same port with the new rule, so a
     * client is refused (or let in) from its next request. */
    ChkAgentToken_Click() {
        if (this.filling) return;
        ControlPort.requireToken = ChkAgentToken.Active;
        const port = this.ide.controlPort;
        if (port && port.address) this.ide.startControl(port.port);
        this.fill();
    }

    BtnAgentCopyUrl_Click()    { Clipboard.Copy(TxtAgentUrl.Text); }
    BtnAgentCopyToken_Click()  { Clipboard.Copy(TxtAgentToken.Text); }
    BtnAgentCopyConfig_Click() { Clipboard.Copy(TxtAgentConfig.Text); }

    BtnAgentNewToken_Click() {
        this.confirm = ConfirmForm.ask(
            Locale.Text("New token"),
            Locale.Text("Make a new token? Every client configured with the old one stops reaching this IDE until it is given the new one."),
            Locale.Text("New token"),
            () => {
                this.ide.renewControlToken();
                this.fill();
            });
    }

    BtnAgentClose_Click() { this.Close(); }

    Form_Close() {
        if (this.ide && this.ide.agentForm === this) this.ide.agentForm = null;
    }
}
