#!/usr/bin/env bash
# Spell on the machine's dictionaries and the person's own words, in
# directories of its own: a run must not add words to anybody's dictionary.
#
#   tests/spell.sh
#   BINTANA=/other/bintana tests/spell.sh
#
# A build without liblanguage, or whose liblanguage has no Hunspell, says so
# and exits 2: a run that proved nothing must not end well.
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2

BINTANA=${BINTANA:-./build/bintana}
if [[ ! -x $BINTANA ]]; then
    echo "no runtime at $BINTANA -- build first: cmake --build build" >&2
    exit 2
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/dicts" "$tmp/data" "$tmp/config/enchant"

# Polish in the encoding its real dictionary has, which is not UTF-8.
printf 'SET ISO8859-2\nTRY abc\n' > "$tmp/dicts/pl_PL.aff"
printf '2\nza\277\363\263\346\nkot\n' > "$tmp/dicts/pl_PL.dic"
printf 'SET UTF-8\nTRY abc\n' > "$tmp/dicts/nl_NL.aff"
printf '3\nhuis\nboom\nl'"'"'eau\n' > "$tmp/dicts/nl_NL.dic"
printf 'SET UTF-8\nTRY abc\n' > "$tmp/dicts/tlh_XX.aff"
printf '1\nqapla\n' > "$tmp/dicts/tlh_XX.dic"
printf 'Bintana\n' > "$tmp/config/enchant/nl_NL.dic"
printf '# a comment\nTandil\r\nBintana\n' > "$tmp/config/enchant/pl_PL.dic"

run() {   # LANGUAGE words...
    local language=$1; shift
    env -u ENCHANT_CONFIG_DIR LANGUAGE="$language" LC_ALL=C.UTF-8 \
        XDG_DATA_HOME="$tmp/data" \
        XDG_CONFIG_HOME="$tmp/config" LIBLANGUAGE_HUNSPELL_PATH="$tmp/dicts" \
        timeout "${TIMEOUT:-30}" "$BINTANA" tests/spell "$@" 2>&1 | sed -n 's/^=//p'
}

passed=0 failed=0
is() {   # what expected actual
    if [[ $3 == "$2" ]]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        printf 'FAIL  %s: expected "%s", got "%s"\n' "$1" "$2" "$3"
    fi
}

list=$(run nl_NL list)
if [[ $list != *nl_NL* ]]; then
    echo "spell.sh: this build cannot use a Hunspell dictionary" >&2
    exit 2
fi
own="$tmp/data/liblanguage/personal.dic"

[[ $list == *"nl_NL=Nederlands (Nederland)|"* ]]; is "a dictionary has its own name" 0 $?
[[ $list == *"pl_PL=Polski (PL)|"* ]];  is "a region nobody named keeps its letters" 0 $?
[[ $list == *"tlh_XX=tlh (XX)"* ]];     is "and so does a language" 0 $?
is "the desktop's language is the one in use"   pl_PL "$(run pl_PL used)"
is "the second choice, when the first is not here" nl "$(run ja:nl used)"

is "a dictionary that is not in UTF-8"          kott  "$(run C scan pl_PL 'zażółć kot kott')"
is "and its corrections"                        kot   "$(run C fix pl_PL kott)"
is "a word that is only its pieces"             "huis'bom" "$(run C scan nl_NL "huis'boom huis'bom l’eau")"
is "with the wrong piece corrected"             "huis'boom" "$(run C fix nl_NL "huis'bom" | cut -d, -f1)"
is "a dictionary has no grammar"                0     "$(run C grammar nl_NL)"

is "what Enchant kept is known, in any language" "" "$(run C scan tlh_XX 'qapla Bintana Tandil')"
is "in one file, sorted"                        "Bintana Tandil" "$(tr '\n' ' ' < "$own" | sed 's/ $//')"
is "and Enchant's own stays"                    Bintana "$(cat "$tmp/config/enchant/nl_NL.dic")"

is "Add counts in every language, at once"      "" "$(run C add nl_NL zzword)"
is "and in the next program"                    "" "$(run C scan pl_PL zzword)"
is "Ignore is not written"                      "" "$(run C ignore nl_NL zzother)"
is "so the next program marks it"               zzother "$(run C scan nl_NL zzother)"
is "a word with two lines cannot be saved"      refused "$(run C refused nl_NL $'two\nlines')"

# The person's packs, seen from a directory that is not theirs.
packs=${XDG_DATA_HOME:-$HOME/.local/share}/liblanguage
if [[ -e $packs/es.llpack ]]; then
    mkdir -p "$tmp/late/liblanguage"
    ln -s "$(realpath "$packs/es.llpack")" "$tmp/late/liblanguage/"
    late=$(XDG_DATA_HOME="$tmp/late" LIBLANGUAGE_HUNSPELL_PATH="$tmp/dicts" LANGUAGE=C \
           LC_ALL=C.UTF-8 XDG_CONFIG_HOME="$tmp/config" timeout "${TIMEOUT:-30}" \
           "$BINTANA" tests/spell late es "Los puntos de la recta pertenece al plano." \
           2>&1 | sed -n 's/^=//p')
    is "the rules wait for Grammar and keep the words" "1 zzword waited" "$late"
else
    echo "spell.sh: no es.llpack for this person; the rules' own load was not tried"
fi

rm -r "$tmp/config/enchant" "$tmp/data/liblanguage"
is "without Enchant's there is nothing to take" Bintana "$(run C scan nl_NL 'huis Bintana')"
[[ ! -e $own ]]; is "and nothing is written until Add" 0 $?
is "which makes the directory"                  "" "$(run C add nl_NL Bintana)"
is "and the file"                               Bintana "$(cat "$own")"

echo "spell.sh: $passed passed, $failed failed"
(( failed == 0 ))
