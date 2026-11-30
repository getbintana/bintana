/*
 * The vault's file, sealed: what is on disk is `Cipher`'s and nothing else.
 *
 * The entries are JSON, and the JSON is sealed with `Cipher.Encrypt` --
 * AES-256-GCM, a fresh nonce every time -- before it touches the disk. GCM
 * authenticates: `Cipher.Decrypt` with the wrong key, or of a file one byte
 * of which was changed, **throws** rather than answering garbage, so `open`
 * either answers the entries that were saved or refuses.
 *
 * The key is 32 bytes from `Random.Bytes`, the operating system's source --
 * never `Math.random`, whose output can be predicted from a few samples. It
 * travels as hex, because `Keyring` keeps text.
 *
 * No form here and no `Keyring`: this file is the part `--selftest` can prove
 * without touching anybody's real keyring.
 */
"use strict";

/* What a generated password is made of: no `l`, `1`, `O` or `0`, which a
 * person copying one by hand cannot tell apart. */
const PASSWORD_ALPHABET =
    "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789-_.!?@#%+=";

class Sealed {

    /* A new key, as the hex `Keyring` stores. */
    static newKey() {
        return Random.Bytes(32).ToHex();
    }

    /* Eight hex digits that say *which* key, without saying the key: what
     * the status line shows so two machines can be compared by eye. */
    static fingerprint(keyHex) {
        return Hash.Sha256(Bytes.FromHex(keyHex)).slice(0, 8);
    }

    /* The entries in `path`, `[]` when there is no file yet. Throws when the
     * key is not the one it was sealed with or the file was changed. */
    static open(path, keyHex) {
        if (!File.Exists(path)) return [];
        const plain = Cipher.Decrypt(File.LoadBytes(path), Bytes.FromHex(keyHex));
        return JSON.parse(plain.ToText());
    }

    /* Seals `entries` into `path`. Two saves of the same entries are two
     * different files: the nonce is new each time, so nobody can tell from
     * the outside that nothing changed. */
    static save(path, keyHex, entries) {
        const sealed = Cipher.Encrypt(JSON.stringify(entries), Bytes.FromHex(keyHex));
        File.SaveBytes(path, sealed);
    }

    /*
     * A password of `length` characters, each one chosen independently and
     * uniformly from the alphabet. `Random.Int(min, max)` includes both ends
     * and gives every value the same chance -- which `Math.floor(x * n)` over
     * a random float does not quite, and which matters here.
     */
    static password(length) {
        let out = "";
        for (let i = 0; i < length; i++)
            out += PASSWORD_ALPHABET[Random.Int(0, PASSWORD_ALPHABET.length - 1)];
        return out;
    }
}
