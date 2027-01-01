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
#
# **The last questions are about one crash**: GTK 4.24.2 in
# `gtk_css_style_snapshot_outline`, with the style of the control it is drawing
# gone. There `rsi` is the widget and `rdi` the style it began with; 0x18 is a
# widget's private part, 0x50 in it the CSS node, 0x50 in that the style the node
# has now. Two addresses say that it was replaced while drawing, one that it was
# released too often or written over; the second word is its reference count.
# Anywhere else they mean nothing, so they come last, and a call that faults is
# unwound. They go when that crash is explained.
set width 0
set logging enabled on
continue
thread apply $_thread -s backtrace 40
thread apply $_thread -s info registers
thread apply $_thread -s x/3i $pc
info sharedlibrary lib\(gtk\|glib\|gobject\|gio\)
echo \n-- every thread --\n
thread apply all -s backtrace 15
echo \n-- the control being drawn, its style before and now --\n
set unwind-on-signal on
thread apply $_thread -s output ((char *(*)(unsigned long long)) g_type_name)(**(unsigned long long **) $rsi)
echo \nbefore:
thread apply $_thread -s x/16gx $rdi
echo \nnode:
thread apply $_thread -s x/18gx *(unsigned long long *) (*(unsigned long long *) ($rsi + 0x18) + 0x50)
echo \nnow:
thread apply $_thread -s x/16gx *(unsigned long long *) (*(unsigned long long *) (*(unsigned long long *) ($rsi + 0x18) + 0x50) + 0x50)
set logging enabled off
continue
continue
continue
