/*
 * A chat window for everybody on this network who runs the same example.
 *
 * Start it on two machines on the same network -- or twice on one -- and
 * each finds the other in a few seconds, with no address typed and no server
 * anywhere. The sockets are `ChatNode`'s; this form is what a person sees:
 * who is around, the conversation, a line to send, and a name to send it as.
 *
 * **It listens on the network**, which is `Host: "any"` in `ChatNode` -- a
 * word somebody has to type, because a port open to the network is a door.
 * What comes in through it is shown as text and nothing else: a line is
 * parsed as JSON, and a line that is not the chat's is dropped.
 *
 * The status line is `Network`: whether this machine reaches anything at all
 * (`Connectivity`), raised again when that changes (`OnChange`) -- a chat on
 * the local network works with `"Local"`, no internet needed.
 *
 *   bintana examples/chat
 *   bintana examples/chat --selftest    # two nodes on loopback; exits 0
 */
"use strict";

class ChatForm extends Form {

    Form_Open() {
        this.test = Application.Arguments.includes("--selftest");
        if (this.test) this.Remember = false;

        TxtNick.Text = this.test ? "ana"
                                 : Settings.Get("nick", Environment.UserName || "me");

        this.node = new ChatNode({
            Nick: TxtNick.Text,
            Host: this.test ? "local" : "any",
            UdpPorts: this.test ? [0] : undefined,
            AnnounceTo: this.test ? [] : undefined,
            OnPeers: (peers) => this.showPeers(peers),
            OnLine: (nick, text) => this.write(nick, text),
        });
        try {
            this.node.start();
        } catch (e) {
            this.node = null;
            Message.Error("The chat could not start:\n{0}", e.message);
            BtnSay.Enabled = TxtSay.Enabled = false;
            return;
        }

        Network.OnChange = () => this.network();
        this.network();
        this.showPeers([]);
        TxtSay.SetFocus();

        if (this.test) Timer.After(0, () => this.selfTest());
    }

    Form_Close() {
        Network.OnChange = null;
        if (this.node) this.node.stop();
        return false;
    }

    /* --- saying ------------------------------------------------------------ */

    BtnSay_Click() {
        const text = TxtSay.Text.trim();
        if (!text || !this.node) return;
        const heard = this.node.say(text);
        this.write(TxtNick.Text, heard ? text : Locale.Text("{0}  (nobody around to hear it)", text));
        TxtSay.Text = "";
        TxtSay.SetFocus();
    }

    /* A new name is announced at once, so the others' lists follow. */
    TxtNick_LostFocus() {
        const nick = TxtNick.Text.trim() || Environment.UserName || "me";
        TxtNick.Text = nick;
        if (!this.node || nick === this.node.nick) return;
        this.node.rename(nick);
        if (!this.test) Settings.Set("nick", nick);
    }

    /* --- what is shown ----------------------------------------------------- */

    write(nick, text) {
        TxtLog.Append(`${Locale.Date(new Date(), "Time")}  ${nick}: ${text}\n`);
    }

    showPeers(peers) {
        LstPeers.Items = peers.map((p) => `${p.Nick}  (${p.Host})`);
        LblPeers.Text = peers.length
            ? Locale.Plural("{0} around", "{0} around", peers.length)
            : Locale.Text("Nobody around yet");
    }

    network() {
        const said = {
            None: Locale.Text("no network"),
            Local: Locale.Text("the local network, no internet"),
            Routed: Locale.Text("a network with a way out"),
            Full: Locale.Text("the internet"),
            Portal: Locale.Text("a network that wants a sign-in first"),
        };
        LblNet.Text = Locale.Text("Reaches: {0}", said[Network.Connectivity] ||
                                                  Locale.Text("not known yet"));
    }

    /* --- --selftest -------------------------------------------------------- */

    /*
     * A second node, "bea", in this same process, both on loopback and each
     * announcing straight to the other's UDP port (a broadcast does not go
     * through loopback). The window's node must find bea, bea must find it,
     * and a line said in the window must arrive at bea -- and the other way.
     */
    selfTest() {
        Application.OnError = (message) => {
            Logger.Error(`chat: ${message}`);
            Application.Quit(1);
        };
        const heardByBea = [];
        const bea = new ChatNode({ Nick: "bea", Host: "local", UdpPorts: [0], AnnounceTo: [],
                                   OnLine: (nick, text) => heardByBea.push(`${nick}: ${text}`) });
        const beaPort = bea.start();
        bea.announceTo = [{ Host: "127.0.0.1", Port: this.node.udp.Port }];
        this.node.announceTo = [{ Host: "127.0.0.1", Port: beaPort }];
        bea.announce();
        this.node.announce();

        const wrong = [];
        const check = (what, ok) => { if (!ok) wrong.push(what); };
        const finish = () => {
            bea.stop();
            Console.WriteLine(wrong.length ? `chat: wrong: ${wrong.join("; ")}` : "chat: ok");
            Application.Quit(wrong.length ? 1 : 0);
        };
        const waitFor = (cond, then, left = 50) => {
            if (cond() || left === 0) then();
            else Timer.After(100, () => waitFor(cond, then, left - 1));
        };

        waitFor(() => LstPeers.Count === 1 && bea.peers.size === 1, () => {
            check("the window finds bea", LstPeers.Count === 1 && LstPeers.Items[0].startsWith("bea"));
            check("and bea finds the window", bea.peers.size === 1);

            TxtSay.Text = "hola";
            this.BtnSay_Click();
            waitFor(() => heardByBea.length > 0, () => {
                check("a line said in the window reaches bea", heardByBea[0] === "ana: hola");

                bea.say("¿qué tal?");
                waitFor(() => TxtLog.Text.includes("bea: ¿qué tal?"), () => {
                    check("and bea's answer reaches the window", TxtLog.Text.includes("bea: ¿qué tal?"));
                    finish();
                });
            });
        });
    }
}
