/*
 * One person on the chat: who is around, and the lines to and from them.
 *
 * No server anywhere. Each running copy is a node, and a node is three
 * sockets' worth of work:
 *
 *   finding  a `UdpSocket` that says *here I am* every three seconds to the
 *            whole network (`255.255.255.255`, with `Broadcast` on) and hears
 *            everybody else say it. A datagram is one message -- one `Send`
 *            is one `OnData` -- which is what an announcement wants. A node
 *            not heard from in ten seconds has gone.
 *   hearing  a `ServerSocket` on a port the system picks (`Port: 0`, read
 *            back after `Listen`); the announcement says which, so nobody
 *            has to agree on a number. Each connection reads **lines**
 *            (`Line: true`): TCP is a stream with no messages in it, and a
 *            line is the framing this protocol chose.
 *   talking  a `Socket` to each node heard of, connected the first time
 *            there is something to say and kept. `Write` never blocks; a
 *            line said before `OnConnected` waits in a queue of our own.
 *
 * What goes over the wire is JSON, one object per datagram or per line, and
 * every one carries `app` so a stray packet on the same port is ignored.
 *
 * **The UDP port.** Broadcast reaches a port, not a program, so every node
 * listens on one of a few known ports (`CHAT_PORTS`) and announces to all of
 * them: the first copy on a machine takes 47800, a second one 47801, and the
 * two still find each other. That is the one number in here.
 *
 * Nothing in this class touches a window, which is why `--selftest` can run
 * two of them in one process, on loopback, and watch one hear the other.
 */
"use strict";

const CHAT_APP   = "bintana-chat/1";
const CHAT_PORTS = [47800, 47801, 47802, 47803, 47804, 47805, 47806, 47807, 47808, 47809];
const CHAT_EVERY = 3000;
const CHAT_GONE  = 10000;

class ChatNode {

    /*
     * new ChatNode({ Nick, Host, UdpPorts, AnnounceTo, OnPeers, OnLine })
     *
     *   Host        `"any"` to be reachable from the network, `"local"` for
     *               this machine only -- the same two words `Http.Server`
     *               uses, and opening a port to the network is the one you
     *               have to type
     *   UdpPorts    the ports to try to bind, in order; `[0]` for any
     *   AnnounceTo  `[{ Host, Port }]` to announce to; the broadcast address
     *               on every `CHAT_PORTS` when not given
     *   OnPeers     `(peers)` whenever somebody arrives or leaves
     *   OnLine      `(nick, text, host)` for every line somebody said
     */
    constructor(options) {
        this.nick       = options.Nick;
        this.host       = options.Host || "local";
        this.udpPorts   = options.UdpPorts || CHAT_PORTS;
        this.announceTo = options.AnnounceTo ||
                          CHAT_PORTS.map((port) => ({ Host: "255.255.255.255", Port: port }));
        this.onPeers    = options.OnPeers || (() => {});
        this.onLine     = options.OnLine || (() => {});

        this.id    = Random.Uuid();
        this.peers = new Map();       /* id -> { Id, Nick, Host, Port, Seen } */
        this.links = new Map();       /* id -> { socket, queue } */
    }

    /* Listens, binds the first free UDP port and starts announcing. Answers
     * the UDP port it got. */
    start() {
        this.server = new ServerSocket({ Host: this.host, Port: 0 });
        this.server.OnConnection = (client) => {
            client.Line = true;
            client.OnLine = (line) => this.heard(line, client.RemoteHost);
        };
        this.server.Listen();

        this.udp = null;
        for (const port of this.udpPorts) {
            const udp = new UdpSocket({ Host: this.host, Port: port, Broadcast: true });
            try {
                udp.Bind();
            } catch (e) {
                continue;             /* taken: another copy on this machine */
            }
            this.udp = udp;
            break;
        }
        if (!this.udp) throw new Error(`none of the ports ${this.udpPorts.join(", ")} is free`);
        this.udp.OnData = (bytes, from) => this.announced(bytes.ToText(), from);

        this.timer = Timer.Every(CHAT_EVERY, () => {
            this.announce();
            this.expire();
        });
        this.announce();
        return this.udp.Port;
    }

    stop() {
        if (this.timer) this.timer.Stop();
        for (const link of this.links.values()) link.socket.Close();
        this.links.clear();
        if (this.udp) this.udp.Close();
        if (this.server) this.server.Stop();
    }

    rename(nick) {
        this.nick = nick;
        this.announce();
    }

    /* --- finding ----------------------------------------------------------- */

    announce() {
        const said = JSON.stringify({ app: CHAT_APP, id: this.id, nick: this.nick,
                                      port: this.server.Port });
        for (const to of this.announceTo) {
            try {
                this.udp.Send(said, to.Host, to.Port);
            } catch (e) {
                /* No route to that address right now -- the cable is out, the
                 * Wi-Fi is changing. The next round tries again. */
            }
        }
    }

    announced(text, from) {
        let said;
        try { said = JSON.parse(text); } catch (e) { return; }
        if (!said || said.app !== CHAT_APP || said.id === this.id) return;

        const known = this.peers.get(said.id);
        this.peers.set(said.id, { Id: said.id, Nick: String(said.nick), Host: from.Host,
                                  Port: Number(said.port), Seen: Date.now() });
        if (!known || known.Nick !== said.nick) this.onPeers(this.list());
    }

    expire() {
        let gone = false;
        for (const peer of [...this.peers.values()]) {
            if (Date.now() - peer.Seen < CHAT_GONE) continue;
            this.peers.delete(peer.Id);
            const link = this.links.get(peer.Id);
            if (link) link.socket.Close();
            gone = true;
        }
        if (gone) this.onPeers(this.list());
    }

    /* Everybody around, in the desktop's order of names. */
    list() {
        return [...this.peers.values()].sort((a, b) => Locale.Compare(a.Nick, b.Nick));
    }

    /* --- talking and hearing ----------------------------------------------- */

    /* One line to everybody heard of. Answers to how many it went. */
    say(text) {
        const line = `${JSON.stringify({ app: CHAT_APP, nick: this.nick, text })}\n`;
        for (const peer of this.peers.values()) this.send(peer, line);
        return this.peers.size;
    }

    send(peer, line) {
        let link = this.links.get(peer.Id);
        if (!link) {
            const socket = new Socket({ Host: peer.Host, Port: peer.Port, Timeout: 3000 });
            link = { socket, queue: [] };
            this.links.set(peer.Id, link);
            socket.OnConnected = () => {
                for (const queued of link.queue) socket.Write(queued);
                link.queue = [];
            };
            /* A link that closed -- the other side quit, the network went --
             * is forgotten; the next line opens a new one. */
            socket.OnClosed = () => {
                if (this.links.get(peer.Id) === link) this.links.delete(peer.Id);
            };
            socket.OnError = () => {};
            socket.Connect();
        }
        if (link.socket.Connected) link.socket.Write(line);
        else link.queue.push(line);
    }

    heard(line, host) {
        let said;
        try { said = JSON.parse(line); } catch (e) { return; }
        if (!said || said.app !== CHAT_APP) return;
        this.onLine(String(said.nick), String(said.text), host);
    }
}
