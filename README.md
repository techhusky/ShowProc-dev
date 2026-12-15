# ShowProc

`ShowProc` displays process information for all currently running
tasks & processes. It is intended to be a replacement for the
AmigaOS `status` command.

A MUI-based graphical version, `ShowProcMUI`, is also included.

## Improvements over `status`

* Displays information about all tasks and process by default
  with options to display a Shell/CLI processes-specific table.
* Uses table views for better readability
* Displays full information by default with options to show less
  detail
* The `COMMAND` argument supports the use of standard AmigaOS
  wildcards. For example, `Workb#?` will match the Workbench process.
* Displays additional information including:
  * How much of the stack is in use
  * Failat level
  * Last return code
  * Whether or not it is a background process

## ShowProcMUI

`ShowProcMUI` is a MUI-based graphical front end for ShowProc. It
displays the same task/process information in a windowed,
multi-column list. 

* Requires MUI 3.8 or higher and the NList class library
  (`NList.mcc`/`NListview.mcc` in `MUI:Classes`)
* Column titles are clickable to sort the list; clicking a title
  again reverses the direction and a qualified click (Shift by
  default) sets a secondary sort key
* Run `ShowProcMUI CLI=SHELL` to show only Shell/CLI processes
  (the default is all tasks and processes)
  view toggle and Quit
* The Task menu can kill the selected task (after a confirmation
  prompt) or send it a break signal, refreshing automatically
* See `ShowProcMUI.help` for full documentation

## Requirements

* AmigaOS/Kickstart 2.04 (V37) or above (m68k only)
* In order to display the full information properly, a Shell/CLI
  window that is at least 80 characters in width is needed.
* The MUI front end (`ShowProcMUI`) additionally requires MUI 3.8
  or higher and the NList class library (`NList.mcc`/`NListview.mcc`,
  e.g. from the NList package on Aminet).
* A large stack of 32768 is recommended to avoid warning messages from
  MUI.  The stack size is automatically set in the .info file.  If run
  from the command line, the `stack` command can be used to increase the
  default stack size.

### Tested configurations

* AmigaOS 3.2.3 (V47)
* AmigaOS 3.9 (V45)
* AmigaOS 3.5 (V44) using Kickstart 3.1 ROM (V40)
* AmigaOS 3.1 (V40)
* AmigaOS 2.04 (V37)

## Installation Instructions

1. Copy the `ShowProc` executable to the `SYS:C` drawer or another
   location in your system's PATH. The MUI version, `ShowProcMUI` with
   with its associated .info file can be copied whereever you prefer.
2. The `ShowProc.help` and `ShowProcMUI.help` files can be integrated
   into the AmigaOS 3.2 help system by copying them to the
   `HELP:English/Sys/Commands` drawer. Otherwise, copy them to
   whatever location you prefer.

## License

The app and source code are free to use under the terms of the MIT
License. See the LICENSE.txt file for details.

## Source Code

The source code for the application is available on GitHub at
<https://github.com/deeveon/ShowProc>.

### Building

* **SAS/C 6.58:** in the `src` drawer, run
  `sc ShowProc.c ShowProcCore.c`. Compiler and linker options come
  from `SCOPTIONS`. (The MUI front end is only built with vbcc.)
* **vbcc (cross-compile):** set `VBCC` to the vbcc install, `NDK32` to
  the AmigaOS 3.2 NDK, `MUISDK` to the MUI 3.8 SDK and `NLLIB` to the
  NList developer files, put `$VBCC/bin` in your `PATH`, then run
  `make` from the project root. The executables are written to
  `build/ShowProc` and `build/ShowProcMUI`. To create a zip package
  suitable for distribution, run `make zip-pkg`.

## Version History

| Version | Description                                             |
|:-------:|---------------------------------------------------------|
| 37.1    | Initial release |
| 37.2    | - Added ability to display all tasks and processes, which is now the default view.<br>- Added checking the version of Workbench/Kickstart at startup. |
| 37.3 (WIP) | - Added more error checking/handling to resolve some potential edge case issues.<br>- Adjusted output to fit on a 640 pixel wide display. |
| 37.4    | Added ShowProcMUI GUI frontend and VBCC cross-compiler support |
