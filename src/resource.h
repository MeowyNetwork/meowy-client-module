#pragma once
// Resources in gmcl_meowy (src/meowy.rc).
#define IDI_MEOWY 101        // the pack's icon: taskbar badge, tray icon, Start-menu shortcut (icon index 0)
#define IDR_NOTIFY_PNG 102   // the toast's logo (written to %LOCALAPPDATA%\MeowyClientPack\notify_icon.png)
#define IDR_DXVK_D3D9 160    // DXVK 3.1.1's x64 d3d9.dll, LZMS-packed (64-bit only: dxvk_blob.rc, made by CMakeLists.txt; src/dxvk.h)
#define IDR_DXVK_SHIM 161    // the pack's d3d9.dll shim (src/dxvk_shim), as built (64-bit only: dxvk_blob.rc)
#define IDR_RESILIENCE_LOGIC_LUA 103   // src/lua/resilience_logic.lua: connection resilience's rules (menu state)
#define IDR_RESILIENCE_LUA 104         // src/lua/resilience.lua: its menu glue and UI
#define IDR_DOCTOR_LOGIC_LUA 105       // src/lua/doctor_logic.lua: the PC doctor's rules (menu state)
#define IDR_DOCTOR_LUA 106             // src/lua/doctor.lua: its settings tab and meowy_doctor
#define IDR_UI_LUA 107                 // src/lua/ui.lua: the menu UI kit (cards, buttons, prompts)
#define IDR_HOME_LOGIC_LUA 108        // src/lua/home_logic.lua: the main menu's Home card, its rules
#define IDR_HOME_LUA 109              // src/lua/home.lua: the Home card on the menu page
#define IDR_MENU_PAGE_LUA 110         // src/lua/menu_page.lua: the Meowy home screen (preview), its Lua side
#define IDR_MENU_SHELL_JS 111         // src/menu/shell.js: that home, put into the stock menu page
#define IDR_CONSOLE_LOGIC_LUA 112     // src/lua/console_logic.lua: the Meowy console's rules
#define IDR_CONSOLE_LUA 113           // src/lua/console.lua: the Meowy console window (meowy_console)
#define IDR_MENU_BROWSER_JS 114       // src/menu/browser.js: Find servers, the pack's own (goes in with shell.js)
#define IDR_SETTINGS_GUARD_LOGIC_LUA 130   // src/lua/settings_guard_logic.lua: what servers changed in your settings, its rules
#define IDR_SETTINGS_GUARD_LUA 131         // src/lua/settings_guard.lua: its prompt, and the config.cfg copies' commands
#define IDR_CONTENT_LOGIC_LUA 115     // src/lua/content_logic.lua: the content platform's rules (adverts, plans, consent)
#define IDR_BROWSE_LOGIC_LUA 116      // src/lua/browse_logic.lua: Find servers' rules for Meowy's server index (BrowseLogic)
#define IDR_PARTY_LOGIC_LUA 117       // src/lua/party_logic.lua: parties' rules (PartyLogic)
#define IDR_PARTY_LUA 118             // src/lua/party.lua: parties, menu glue
#define IDR_SETTINGS_LUA 140            // src/lua/settings.lua: meowy.Setting, menu_settings.txt, what servers may not change (the first menu chunk)
#define IDR_MULTICORE_LOGIC_LUA 141      // src/lua/multicore_logic.lua: multicore rendering's crash guard, its rules (MulticoreLogic)
#define IDR_HOOKS_LOGIC_LUA 143          // src/lua/hooks_logic.lua: the hook registry and its crash guard, their rules (HooksLogic)
#define IDR_FRAMES_LOGIC_LUA 145         // src/lua/frames_logic.lua: the frame recorder's rules (FramesLogic)
#define IDR_FRAMES_LUA 146               // src/lua/frames.lua: the frame recorder, menu glue
#define IDR_CRASH_LOGIC_LUA 147          // src/lua/crash_logic.lua: what a crash was, in plain words (CrashLogic)
#define IDR_CRASH_LUA 148                // src/lua/crash.lua: the crash explainer, menu glue
#define IDR_HOOKS_LUA 144                // src/lua/hooks.lua: the hook registry, menu glue (the second menu chunk)
#define IDR_MULTICORE_LUA 142            // src/lua/multicore.lua: multicore rendering on by default, menu glue and its switch
