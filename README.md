# Şalgam
## Wine Wrapper with Automated Dependency Resolution for Pardus
<img src="/assets/images/logo.png" alt="drawing" width="90" alt="Şalgam Logo"/>

> **Şalgam** offers a refreshing support for *aged wine*.

Şalgam is a PROOF-OF-CONCEPT Wine wrapper that aims to catch errors coming from Wine, parse and solve them, then relaunch the application without the user having to troubleshoot anything themselves.
Currently Şalgam runs only under a single Wine prefix, with a limited implementation targeting mostly environment and dependency errors, and is not recommended for use.

Easy installation for Şalgam on Pardus:
Run `install.sh`

Easy uninstallation for Şalgam on Pardus:
Run `uninstall.sh`

For platforms that do not have APT and cannot run the scripts, you need to install wine and winetricks on your platform, then compile Şalgam and place the necessary config files into place.

To compile:
`gcc salgam.c evaluator.c $(pkg-config --cflags --libs glib-2.0) -o salgam`

Then, if the environment variable `$XDG_DATA_HOME` is set, put the .conf files in `$XDG_DATA_HOME/salgam`. If not, put them in `$HOME/.local/share/salgam`.


