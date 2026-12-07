# Şalgam
## Wine Wrapper with Automated Dependency Resolution for Pardus 25.2
<img src="/assets/images/logo.png" alt="drawing" width="90" alt="Şalgam Logo"/>

> **Şalgam** offers a refreshing support for *aged wine*.

Şalgam is a PROOF-OF-CONCEPT Wine wrapper that aims to catch errors coming from Wine, parse and solve them, then relaunch the application without the user having to troubleshoot anything themselves.
Currently Şalgam runs only under a single Wine prefix, with a limited implementation targeting mostly environment and dependency errors, and is not recommended for use.

### System Requirements:
Same requirements as Wine, changes depending on the application.

Necessary software and libraries:
> Using Pardus version 25.2 is recommended.
- Wine
- Winetricks
- glib

### Installation

First, clone the repo: `git clone https://github.com/ekaraduman/salgam.git`

Then, if you are using Pardus, just run the installation script with: `./install.sh`

For other platforms that do not have APT or cannot run the scripts, you need to install Wine, Winetricks and glib on your platform, then compile Şalgam and put the necessary configuration files into place.

To compile Şalgam: `gcc salgam.c evaluator.c $(pkg-config --cflags --libs glib-2.0) -o salgam`

Then, if the environment variable `$XDG_DATA_HOME` is set, put the `solutions.conf` and `parsers.conf` in `$XDG_DATA_HOME/salgam`. If not, put them in `$HOME/.local/share/salgam`.

### Removal

- Easy uninstall for Şalgam on Pardus: Run `uninstall.sh`
- If you compiled it yourself, undo everything you did while installing it.

### How to use Şalgam

- From terminal: `salgam <.exe/.msi-file-name>`
- From terminal with verbose output: `salgam -v <.exe/.msi-file-name>` or `salgam --verbose <.exe/.msi-file-name>`
- If the installation script was used and it was installed successfully, double clicking on any .exe or .msi file will automatically start that application with Şalgam.

### Example Use Case for Şalgam

- One day you wake up, decide to install Pardus on your PC, just to realize that there is no Microsoft Paint on it! Unacceptable, you think to yourself while trying to figure out how you can install it. That is where you discover Şalgam, and feel incredibly grateful for this amazing software's existence. It even had a memorable and exciting name, Mamma Mia! Then you go through the installation steps you find that are really easy to follow. After that, you download Microsoft Paint's executable from the World Wide Web and double click on it (make sure you download it from a credible website!). You wait a bit for Şalgam to do its magic, and Vuala! There you go, your beloved Microsoft Paint.
