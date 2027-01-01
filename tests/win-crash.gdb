# What gdb says of a program that crashed on Windows, for a run whose log is all
# there is: `.github/workflows/windows-ide.yml` names it in G_DEBUGGER, the
# command GLib runs from its own exception handler.
#
# gdb has attached and told GLib to go on by now, so the first `continue` meets
# the same fault again with a debugger there to see it. **The `continue`s after
# the stacks let it end the way it would have**, with 0xC0000005: a `kill` ends
# it with 0, and the run would be green. Past the end gdb says there is no
# program, which is the last line of a good report.
#
# **`-s` on every question**: an error stops the script, gdb lets go, and the
# program meets its fault again and calls gdb again, for ever -- a jump to 0 did
# that, where `x/3i $pc` cannot read (measured under Wine, 2027-01-01).
set width 0
set logging enabled on
continue
thread apply $_thread -s backtrace 40
thread apply $_thread -s info registers rip rcx rdx r8 r9
thread apply $_thread -s x/3i $pc
info sharedlibrary lib\(gtk\|glib\|gobject\|gio\)
echo \n-- every thread --\n
thread apply all -s backtrace 15
set logging enabled off
continue
continue
continue
