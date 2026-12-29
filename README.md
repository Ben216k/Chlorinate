# Chlorinate - Error SD Redirect

Chlorinate is a kaiHEN plugin that redirects the console Error History on the NAND to the SD card while booted into kaiHEN. It also automatically extracts Chlorine crash reports from the log into an accessible place on the SD card.

## Requirements

- **For redirection:** exFAT firmware (v23.0.1 variant b)
  - Without, redirection is skipped and errors continue going to the console Error History on the NAND.
  - At least 128 MB of free space is also required, this is overkill, erpt should only use <2.0 MB and the plugin will reserve 32 MB in case storage goes low.
- kaiHEN 1.0.0 or newer

## How does it work?

When Chlorinate starts, it opens the sd card's album folder, changes that open folder's path in FS's memory to `/kaihen/erpt`, then points `erpt` to it.

This only happens after checks, mainly that you use exFAT firmware, `erpt` does have a session to its system save on the NAND, and you have enough space on the SD card. Before switching, it copies the reports and attachments `erpt` lists into `/kaihen/erpt`. To prevent `erpt` from thinking your system shutdown was forced each time, its `forced-shutdown` file is deleted from the system save.

This effect lasts until you reboot. From that point on, `erpt` goes back to using its system save, and the console Error History will reflect what the error log looked like before this plugin started. `sdmc:/kaihen/erpt` holds errors from before rebooting until this plugin loads. After the plugin loads on a new boot, any unsaved crash reports get saved and old files in that directory are deleted.

Do not share `sdmc:/kaihen/erpt`. It holds your console's serial number and connected WiFi names. It is the exact save `erpt` would hold privately in the system. 

Do not change this folder or files within until you reboot if the plugin has run. This is a very easy way to crash your system. Also don't remove the SD card, but HorizonOS will tell you your console will shut down anyway.

You can check if Chlorinate redirected everything properly in `sdmc:/kaihen/plugins/chlorinate/log.txt`, where it will say `the error log is on the SD card until the console restarts`. 

If the console crashes while the plugin is starting to redirect `erpt`, delete `sdmc:/kaihen/plugins/chlorinate/switching.txt`, otherwise Chlorinate will not redirect `erpt`. 

Chlorinate also will transfer any `chlorine-creport.txt` or `crash-report.txt` attachment to `sdmc:/chlorine/YYYY-MM-DD HH-MM-SS <Program Name>.txt` automatically. It does the same processing that the [Chlorine](https://github.com/Ben216k/Chlorine) app would do. 

## Installing

Download `chlorinate.nso` from the [latest release](https://github.com/Ben216k/Chlorinate/releases/latest) and place it at `sdmc:/kaihen/plugins/chlorinate/chlorinate.nso`. Then, reload HEN or use a plugin manager to start Chlorinate.

**Chlorinate requires kaiHEN v1.0.0 or later.**

To uninstall, remove the plugin, then **reboot your console**. Turning off the plugin or reloading HEN without the plugin does not make `erpt` revert to writing to the NAND. `erpt` will continue to write to the SD card until your console reboots. It is only safe to delete `sdmc:/kaihen/erpt` AFTER rebooting your console.

## Building

You need to have devkitPro with [ounce-devkit](https://github.com/ouncebrew/ounce-devkit), Chlorine's source (1.3.0 or newer) and a copy of kaiHEN's source (tag 1.0.0 or newer):

```sh
make KAIHEN=path/to/kaihen CHLORINE=path/to/Chlorine
make test    # computer simulated tests
```

Without the paths, it looks for `kaihen` and `Chlorine` next to this folder. `local.mk` can set them too.

## License

Chlorinate is licensed under GNU General Public License, version 2 only (GPL-2.0-only, [LICENSE](LICENSE)), with the exemption below.

Exemptions:
- [Nintendo](https://github.com/Nintendo) is exempt from GPLv2 licensing and may (at its option) instead license any source code authored for Chlorinate under the Zero-Clause BSD license.