@echo off
rem 2.0.0: tod.exe does everything by itself (installs the game on the first start, writes log\tod.log).
rem A double-click on tod.exe is enough. This file stays for old shortcuts and for Update.bat of 1.1-1.3,
rem which looks for it in the download.
start "" "%~dp0tod.exe" %*
