// Firefox user.js for the Lumia 925 (profile /root/.mozilla/firefox/*.default-release/user.js).
// Installed by gui/install-firefox-prefs.sh. 856 MB RAM, no GPU, two Krait cores.

// Load chrome/userChrome.css (removes the minimum window width)
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);

// Make YouTube send H.264 (cheapest to decode in software, via ffmpeg-libavcodec)
// instead of VP9/AV1, which stall at 100 % CPU.
user_pref("media.av1.enabled", false);
user_pref("media.mediasource.webm.enabled", false);
user_pref("media.mediasource.vp9.enabled", false);

// --- Memory (2026-12-08): Firefox once reached 469 MB RES and the phone froze (OOM + iowait).
// One content process for all tabs instead of one per site (Fission would ignore processCount).
user_pref("fission.autostart", false);
user_pref("dom.ipc.processCount", 1);
user_pref("dom.ipc.processCount.webIsolated", 1);
user_pref("dom.ipc.processPrelaunch.enabled", false);
// Unload background tabs when memory runs low
user_pref("browser.tabs.unloadOnLowMemory", true);
// Do not keep whole previous pages in memory for the back button
user_pref("browser.sessionhistory.max_total_viewers", 0);
// Smaller in-memory caches (KB)
user_pref("browser.cache.memory.capacity", 16384);
user_pref("media.memory_cache_max_size", 16384);
user_pref("image.mem.surfacecache.max_size_kb", 65536);
// No speculative loading
user_pref("network.prefetch-next", false);
user_pref("network.http.speculative-parallel-limit", 0);
user_pref("browser.urlbar.speculativeConnect.enabled", false);
user_pref("browser.places.speculativeConnect.enabled", false);
// Less background work
user_pref("extensions.pocket.enabled", false);
user_pref("browser.newtabpage.activity-stream.feeds.topsites", false);
user_pref("browser.newtabpage.activity-stream.feeds.section.topstories", false);
user_pref("browser.sessionstore.interval", 60000);
