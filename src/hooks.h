#pragma once

// Installs every enabled hook/patch and logs signature verification results.
// Safe to call multiple times; only the first call does work.
void Hooks_InstallAll();

// Ends the 1 ms timer period and clears the installed flag.
// Patches are intentionally never restored: the module is pinned, so detach only
// happens at process exit, when other threads may already have been terminated
// inside patched code. Safe to call multiple times.
void Hooks_Shutdown();
