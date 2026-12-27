# UPSTREAM: a WebSocket server takes 128 KiB from a client and cannot take more

**libsoup 3.6.6 as Fedora 44 ships it (`libsoup3-3.6.6-11.fc44`), 2026-12-27.**

## What happens

A message of 131 072 bytes from a client arrives; one of 131 073 ends the
connection, whatever `max-incoming-payload-size` says. The limit is on the
whole message and only in the server's half: a client receives what it is
told to.

## Why

A message in many frames had no ceiling (CVE-2025-32049). Upstream's fix adds a
property, `max-total-message-size`. The one backported to 3.6 has the check with
`0x20000` written in it and no property: `g_object_class_list_properties` on
`SoupWebsocketConnection` lists `max-incoming-payload-size` alone, while the
library's own sentence speaks of "configured max-total-message-size". An older
libsoup with no fix has no such limit.

## What the runtime does

`websocket_apply_max` (`runtime/src/bta_http.c`) sets both limits to `MaxSize`,
the second by name when the class has it. Where it does not and the library
exports `soup_websocket_extension_process_incoming_message_with_limit`, which
came with the fix, a server's connection has `MaxSize` 131072: the program reads
the limit there is, and `OnError` names it.

## What it leaves

A program that receives more on its server splits the message, or takes it as an
ordinary request, whose `MaxBody` is ours.

## When it can go

When every libsoup the runtime is distributed with has the property. The probe
answers by itself on one that does.
