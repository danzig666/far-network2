A drop-in replacement for the `Network.dll` of Far Manager that doesn't freeze Far while it looks for computers.

- **Far stays usable:** scans run in the background and results show up as they arrive.
- **Esc cancels:** it stops a scan, or gets you out of a blocking network call.
- **Computers are found through WS-Discovery as well,** the protocol of Explorer's Network folder. The legacy browser the stock plugin relies on is gone from most networks.
- **Lists are cached,** also across restarts, and refreshed in the background. Ctrl+R rescans.

## New in 3.0.111

- **`..` goes back to where you came from.** Leaving a computer that is in Favorites, which includes every one with a remembered password, always led to Favorites. Now it only does if you entered from there, or opened the computer directly (`net:name`) with "Browse up to favorites if possible" on.

## New in 3.0.110

- **Much shorter waits when a computer wants a password.** A refused logon from Favorites or while mapping a drive made Windows try WebDAV next: up to 17 s measured, now 0.03 s. It could also hide the real error, so that you got a message instead of the password prompt.
- **Check for updates** in the plugins menu (F11): downloads the latest release, verifies its checksum and replaces the plugin while Far runs. Asks for administrator rights if Far is in Program Files.
- **Computers whose name leads nowhere are reached by their address:** a name that resolves only to an IPv6 address without file sharing gave "The network path was not found" after 8 s. Now it opens, or asks for the password.
- **Remembered passwords are used.** They were saved but never sent, and an empty logon was tried in their place.
- **Fewer refused logons:** the default credentials aren't tried twice. Some servers delay the answer to every refused one.
- **Esc is final:** cancelling a logon no longer brings up the password prompt, or keeps trying in the background.
- **No password prompt for a computer that isn't there** when mapping a drive, and no endless retry with the same drive letter.
- **Logging on to `\\NAS` as someone else no longer disconnects `\\NASWORK`** (any name that starts the same).
- **A server that refused to list its shares isn't taken for an empty one.**

## New in 3.0.109

- **Finds computers that have network discovery turned off** but share files: a NetBIOS query goes to every address of the local subnets (up to a /22) alongside WS-Discovery.
- **Waits longer for WS-Discovery answers** (4 s, three probes): Windows computers often answer only after 2 s or more, and some were missed.
- **No more half-minute wait on a computer whose firewall blocks file sharing:** Enter says "The network path was not found" within 2 s instead of 40 s, and doesn't start another wait once you've closed the error.

## Install

Download `far-network2-*.zip` (not the `-symbols` one) and extract it. Close Far, then in the extracted folder run:

```
powershell -ExecutionPolicy Bypass -File install.ps1
```

It picks the build that matches your `Far.exe` and keeps the original as `Network.dll.stock`. `install.ps1 -Uninstall` puts the original back. To do it by hand, copy `x64\Network.dll` or `x86\Network.dll` over `Plugins\Network\Network.dll`.

Language files, help and settings stay as they are. Needs Far 3 build 6682 or newer.

## Tested and not tested

Run end to end on Far 3.0.6699 x64.

**Not run yet:**
- the x86 build (it compiles and its exports are correct)
- mapping and disconnecting drives
- logging on to a real computer with a password (tested against simulated ones)
- adding and removing favorites
- a network with a working browse server

This is an unofficial build, not from the Far Group, and the DLL isn't code signed.
