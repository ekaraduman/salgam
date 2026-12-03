# Şalgam
## Wine Intermediate Layer for Pardus
<img src="/assets/images/logo.png" alt="drawing" width="90" alt="Şalgam Logo"/>

> **Şalgam** offers a refreshing support for *aged wine*.

Şalgam is a PROOF-OF-CONCEPT Wine wrapper that aims to catch errors coming from Wine, parse and solve them, then relaunch the application without the user having to troubleshoot anything themselves.
Currently Şalgam runs only under a single Wine prefix, with a limited implementation targeting mostly environment and dependency errors, and is not recommended for use.

Easy installation for Şalgam:
Run `install.sh`

Easy uninstallation for Şalgam:
Run `uninstall.sh`

To compile:
`gcc salgam.c evaluator.c $(pkg-config --cflags --libs glib-2.0) -o salgam`


