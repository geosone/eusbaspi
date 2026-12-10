EUSBASPI 0.18 - ASPI manager for USB mass storage
================================================

EUSBASPI.SYS is an ASPI manager (device SCSIMGR$) for DOS.  It makes USB
mass storage devices - sticks, card readers, hard disks, CD/DVD and
floppy drives - usable for DOS ASPI drivers: the OpenASPI drivers that
come with it, or others such as Adaptec's ASPIDISK.SYS and ASPICD.SYS.

Supported:
  - USB controllers: UHCI, OHCI, EHCI (with companion controllers) and,
    with /X, xHCI (USB 3.x, up to 4 controllers),
  - USB hubs (up to 5 levels),
  - Bulk-Only and CBI devices (sticks, disks, card readers, floppy, CD),
  - hot plugging (/H): sticks can be changed while DOS runs, also on
    the ports of hubs,
  - Windows 3.x DOS boxes (with EUSBVXD.386 for OHCI, EHCI and xHCI),
  - other ASPI managers (AHCIASPI.SYS, ASPI8DOS.SYS, ...): EUSBASPI chains
    to a manager loaded before it.

License: GNU General Public License version 2 or (at your option) any later
version (see LICENSE.TXT).  The installer (GDI) is under version 3 (see
GPL3.TXT).
Source:  https://github.com/geosone/eusbaspi


Installation
------------

Run INSTALL.EXE from the distribution disk or directory.  It copies the
files to C:\OPENASPI (shared with AHCIASPI and OpenASPI), adds
EUSBASPI.SYS to CONFIG.SYS and, if Windows 3.x is found, EUSBVXD.386 to
the [386Enh] section of its SYSTEM.INI.  INSTALL /U in
C:\OPENASPI\EUSBASPI removes it again.

The OpenASPI drivers (https://github.com/geosone/OpenAspi) come with it,
each one an option; INSTALL loads the ones chosen after EUSBASPI.SYS:

  ASPIDSK.SYS  sticks, card readers, disks (on by default)
  ASPICDA.SYS  CD/DVD drives (on by default), with SHSUCDX for the drive
               letter and digital CD audio through VSBHDA (CDAUDIO.COM
               switches it)
  ASPIFDD.SYS  ZIP, LS-120, LS-240, Clik!, Jaz, SyQuest
  ASPITAP.SYS  tape drives (TAPECTL.COM)

With EUSBASPI already loaded, ASPISCAN.COM finds ZIP/LS-120 and tape
drives, and their options are preselected.  OpenASPI and SHSUCD have
installers of their own as well; they all share C:\OPENASPI.

CD-ROM: INSTALL puts SHSUCDX in the place of MSCDEX (MS-DOS) or NWCDEX
(DR-DOS) in AUTOEXEC.BAT, with their drivers and drive letters, and adds
" /D:ASPICDA0" to that line (or a new line
"C:\OPENASPI\SHSUCDX.COM /D:ASPICDA0 /A:AUTO").  INSTALL /U puts MSCDEX
or NWCDEX back.

From 0.3: remove it first (INSTALL /U in C:\OPENASPI\EUSBASPI); 0.3 had
loaded Adaptec's ASPIDISK and ASPICD, which use the same drives.

By hand, CONFIG.SYS:

    DEVICE=C:\OPENASPI\EUSBASPI.SYS
    DEVICE=C:\OPENASPI\ASPIDSK.SYS

SYSTEM.INI of Windows 3.x, section [386Enh]:

    device=C:\OPENASPI\EUSBVXD.386

Disable "USB legacy storage" (USB mass storage emulation) in the BIOS
setup if possible: otherwise the BIOS keeps driving the controller.
A USB disk the BIOS already offers as a hard disk (a stick plugged in
at boot, DOS has it as C: or later) is taken over: EUSBASPI finds it by
its size and sector 0 and answers INT 13h for it from then on, so its
drive letter keeps working and ASPI disk drivers give it no second one.
For that EUSBASPI must be loaded low (DEVICE=, not DEVICEHIGH=): the
BIOS can't read into upper memory.


USB mice and keyboards: USBHID
------------------------------

EUSBASPI takes the USB controllers over, and with them a USB mouse and
keyboard the BIOS may have driven.  USBHID.SYS, loaded after EUSBASPI.SYS,
gives the USB mice to DOS as the PS/2 mouse of the BIOS and the USB
keyboards as the keyboard:

    DEVICE=C:\OPENASPI\EUSBASPI.SYS
    DEVICE=C:\OPENASPI\USBHID.SYS [/V]

Then load the mouse driver for a PS/2 mouse in AUTOEXEC.BAT as usual
(Microsoft MOUSE, CuteMouse, Logitech MOUSE).  All USB mice work at once,
on UHCI, OHCI, EHCI and xHCI (/X).  USB keyboards type through the
keyboard controller like a PS/2 keyboard, so KEYB and programs with their
own keyboard handler work too; a held key repeats, and the LEDs follow
Num, Caps and Scroll Lock.  Keyboards need a keyboard controller (8042).
A mouse or keyboard plugged in later is not seen yet.  HIDINFO lists the
USB mice and keyboards EUSBASPI found (/R shows the reports of the first
mouse for 8 seconds).


Unplugging USB drives: USBSYNC
------------------------------

DOS, SMARTDRV and Windows keep written data in caches for a while, and
many USB sticks have a write cache of their own.  Before you unplug a
drive, run

    USBSYNC [/E] [/A] [/Q]          in DOS or a DOS box
    USBSYNC.EXE [/E] [/Q]           in Windows 3.1x (add it to the Program
                                    Manager: File / New / Program Item)

It writes the DOS buffers (and the 32-bit file access cache of Windows
for Workgroups 3.11), the SMARTDRV cache and the write caches of the USB
drives (SYNCHRONIZE CACHE), then says that the drives can be unplugged.

  /E  also stop (eject) the drives; unplug them afterwards
  /A  (DOS) all ASPI host adapters, not only those of EUSBASPI
  /Q  quiet: messages only on errors


Switches
--------

    DEVICE=EUSBASPI.SYS [/F] [/H[:n] [/RMB]] [/ID:name] [/M:F|B] [/T:s] [/X] [/Q] [/V]

  /F       Flat: every LUN an ASPI target of its own, as in 0.5.
           By default each USB device is one ASPI target and its LUNs
           (card reader slots, CD+disk sticks) are ASPI LUNs, so old
           drivers that scan only targets 0-7 still see every disk.
           Use /F for a driver that looks only at LUN 0.  /L selects
           the default and is still accepted.
  /H[:n]   Hot plugging: n drive slots (default 2, ASPI targets 0..n-1)
           that get drive letters from ASPIFDD (or Adaptec's ASPIDISK)
           even when they are empty; setup then also installs ASPIFDD;
           sticks can be plugged in and out while DOS runs.  The driver
           stays larger in memory.  The devices keep their removable
           bit (RMB) as the firmware reports it; the OpenASPI drivers
           also check fixed disks for another device in their slot.
  /RMB     With /H: every device reported removable, for ASPI drivers
           that look for media changes only on removable drives
           (Adaptec's ASPIDISK).
  /ID:name ASPI manager name reported to the clients (up to 16
           characters, default EUSBASPI).
  /M:x     Access to the controller registers: F = flat real mode (not
           with EMM386 and other memory managers), B = BIOS INT 15h
           AH=87h.  Without /M EUSBASPI chooses one that works.
  /T:s     Command timeout in seconds (default 15).
           Optional CD commands (READ SUB-CHANNEL and the like) get at
           most 3 s: some USB CD firmware never answers them.  After
           such a timeout EUSBASPI resets the device and answers that
           command itself with ILLEGAL REQUEST.  A CD drive that went
           silent is woken with TEST UNIT READY and further resets;
           with /H, a USB port reset and enumeration follow if needed.
           READ SUB-CHANNEL is answered by EUSBASPI itself ("no
           current audio status") until the drive got a PLAY AUDIO
           command, and so is a MODE SELECT that only sets 2048 byte
           blocks: some USB CD firmware hangs on them.
  /X       Also take over xHCI (USB 3.x) controllers.
  /Q       Quiet: no messages at boot time.
  /V       Verbose: show the controllers, ports and devices.


Controllers above 4 GB: PCI4G
------------------------------

With "Above 4G Decoding" on in the BIOS setup, the firmware may put the
registers of a USB controller above 4 GB, where DOS drivers cannot reach
them; EUSBASPI then says "BAR above 4 GB: load PCI4G.SYS".
PCI4G.SYS, loaded before EUSBASPI.SYS (and AHCIASPI.SYS), moves the
registers of USB and disk controllers into free space below 4 GB.  It
does that when it is loaded and stays 0 bytes resident:

    DEVICE=C:\OPENASPI\PCI4G.SYS [/V]
    DEVICE=C:\OPENASPI\EUSBASPI.SYS ...

  /V       Also show the free space and the BARs left above 4 GB.

Other devices (graphics cards) stay where the firmware put them.  A
controller behind a PCI bridge gets an address in the bridge's memory
window; when there is no room the message says so.  Turning "Above 4G
Decoding" off in the BIOS setup does the same for all devices.


Files
-----

  EUSBASPI.SYS   the driver
  PCI4G.SYS      moves controller registers placed above 4 GB below it
  EUSBVXD.386    Windows 3.x enhanced mode helper (memory mapped registers)
  USBSYNC.COM    write all cached data before unplugging (DOS)
  USBSYNC.EXE    the same for Windows 3.1x
  ASPITEST.COM   test program: lists the ASPI host adapters and devices
  ASPISCAN.COM   which devices the OpenASPI drivers would take (OpenASPI)
  ASPICTL.EXE    OpenASPI: eject, close, lock, unlock, status and write
                 protection of a drive letter (CD, ZIP, LS-120, ...);
                 installed also as EJECT.EXE, CLOSE.EXE, LOCK.EXE,
                 UNLOCK.EXE, STATUS.EXE, PROTECT.EXE and UNPROTEC.EXE,
                 e.g. EJECT A: or EJECT D: (MS-DOS 7: ASPICTL LOCK and
                 ASPICTL UNLOCK, its LOCK/UNLOCK are COMMAND.COM commands)
  README.TXT     this file
  LICENSE.TXT    GNU General Public License version 2
  GPL3.TXT       GNU General Public License version 3 (the installer)
  INSTALL.EXE    GeosOne DOS Installer (https://github.com/geosone/gdi)
  INSTALL.INI    its configuration

Optional (installed when selected):

  ASPIDSK.SYS    OpenASPI: sticks, card readers, disks (GPL 2+)
  ASPICDA.SYS    OpenASPI: CD/DVD
  SHSUCDX.COM    CD-ROM redirector with digital CD audio (SHSUCD of Jason
  CDAUDIO.COM    Hood, changed; https://github.com/geosone/shsucd)
  SHSUCD.TXT     its readme, SHSUCD.LIC its license
  ASPIFDD.SYS    OpenASPI: ZIP, LS-120 and other removable drives
  ASPITAP.SYS    OpenASPI: tape drives
  TAPECTL.COM    OpenASPI: tape control (rewind, eject, ...)


Notes
-----

  - EUSBASPI polls the controllers and uses no interrupts.
  - This is a first version, tested in QEMU and VirtualBox.  Please report
    problems with the output of "DEVICE=EUSBASPI.SYS /V" and "ASPITEST" at
    the GitHub project.
