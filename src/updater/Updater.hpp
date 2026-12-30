#pragma once

// Self-update from the GitHub releases, see UpdaterConfig.hpp.
//
// Windows cannot overwrite or delete a loaded DLL, but it can rename it. The running DLL is
// renamed to "<name>.dll.<old version>-<time>.old" and the new one is moved into its place.
// New Far instances load the new version; running ones keep the old file until they restart.

namespace updater {

// Plugins menu (F11) > Network browser: check for updates.
void CheckForUpdates();

// Deletes "<name>.dll.*.old" next to the plugin DLL that no Far uses any more.
// Quiet and cheap when there is nothing to delete; safe to call at startup.
void CleanupOldFiles();

}  // namespace updater
