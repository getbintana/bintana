# UPSTREAM: libspelling below 0.4.5 lists no dictionary under the `C` locale

## What the application needed

`Spell.Languages()` to list the installed dictionaries, so a program can build
its language menu from it -- Math Paper's *Text → Spelling language* does --
and so "no dictionary" can be told from "a dictionary I cannot name". Above
all, a list that agrees with `Spell.Available`: a program that sees no
dictionary disables its spelling commands, and one that sees `Available`
enables them.

## What happens

On Ubuntu 24.04 (libspelling 0.2.0, ICU 74) with `hunspell-en-us` installed
and `LANGUAGE=C` -- a CI runner, and Math Paper's `tests/ui.sh`, which sets it
-- `Spell.Available` is `true`, `Spell.Language` is `"en_US"`, words are
checked, and `Spell.Languages()` is `[]`. Math Paper's CI said so in one line
once its test printed what `Spell` answered:

    with no dictionary both spell commands are disabled: not disabled;
    Spell.Available true, Language "en_US", Languages []

and `tests/widgets`' `testSpell` went quiet as "no dictionary installed;
surface only" on the very runner that had one, so the runtime's own dictionary
half never ran in CI.

## Why

`lib/enchant/spelling-enchant-provider.c` lists a dictionary only when ICU can
name it, asking in the first of `g_get_language_names()`:

```c
uloc_getDisplayName (code, names[i], ret, G_N_ELEMENTS (ret), &status);
if (status == U_ZERO_ERROR)          /* 0.2.0 to 0.4.4 */
  return _icu_uchar_to_char (ret, G_N_ELEMENTS (ret));
...
if (name != NULL)
  g_ptr_array_add (ar, spelling_language_info_new (name, lang_tag, group));
```

For the display locale `C` ICU answers with a *warning*, not `U_ZERO_ERROR`
(measured here with ICU 77.1: `-127`, `U_USING_DEFAULT_WARNING`; `en_US` gives
`U_USING_FALLBACK_WARNING`, while `en` and `es_AR` give `U_ZERO_ERROR`). The
loop goes on to the next language name, so a list that reaches `en` finds one;
under `LANGUAGE=C` the list is `C` alone, every name is `NULL` and every
dictionary is left out. 0.4.5 made the test `U_SUCCESS (status)`, which a
warning passes (checked against the tags of the GNOME repository: 0.2.0, 0.2.1,
0.3.0 and 0.4.0 to 0.4.4 have `==`, 0.4.5 to 0.4.10 `U_SUCCESS`). Fedora 44's
0.4.10 lists them under `C`.

## What the runtime does

`spell_languages` in `bta_spell.c` adds the dictionary the default checker
holds when the provider did not list it and does support it, with its code as
its name. So `Available` always implies that `Language` is in `Languages()`,
which `testSpell` asserts before it can return early. The rest of the installed
dictionaries cannot be recovered from outside libspelling: below 0.4.5, under a
locale ICU cannot name languages in, the list is the one in use.

Measured by forcing the provider's list empty in a local build: without the
workaround Math Paper's `ui.sh` failed exactly as the runner did (777 passed, 2
failed, the same two lines), and `testSpell`'s new assertion failed; with it,
both pass, and they pass on 0.4.10 unchanged.

## Prior art

Fixed upstream in libspelling 0.4.5. Not reported from here.

## How much it mattered

A wrong answer rather than a crash, on the LTS distribution CI runs: a program
that trusts `Languages()` decides there is no spell checker, while one that
trusts `Available` enables commands whose language menu is empty. And a test
suite that skips when there is no dictionary skipped on a machine with one.
The workaround goes when the runtime's floor reaches libspelling 0.4.5.
