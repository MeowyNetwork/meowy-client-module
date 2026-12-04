cmake_minimum_required(VERSION 3.20)
project(meowy-client-module LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Facepunch's official module headers, pinned to a commit so builds are
# reproducible. SOURCE_SUBDIR points at a folder that doesn't exist so
# MakeAvailable only downloads (we don't want its example projects).
include(FetchContent)
FetchContent_Declare(gmod_module_base
	GIT_REPOSITORY https://github.com/Facepunch/gmod-module-base.git
	GIT_TAG e0156e5f96cd0bad8eed738f0d20e2c9a14b2a0d  # development: has the 64-bit lua_State layout (master does not)
	SOURCE_SUBDIR do-not-build)
FetchContent_MakeAvailable(gmod_module_base)

# SQLite (public domain), pinned by the SHA3-256 sqlite.org publishes for it:
# only for switching the game's client database's journal mode from the menu
# (src/client_db.h), the one thing the game's own SQLite there can't do (no
# ATTACH). A static library with nothing it doesn't need.
FetchContent_Declare(sqlite
	URL https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip
	URL_HASH SHA3_256=92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30
	DOWNLOAD_NAME sqlite-amalgamation-3540100.zip
	DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(sqlite)
add_library(meowy_sqlite STATIC ${sqlite_SOURCE_DIR}/sqlite3.c)
target_include_directories(meowy_sqlite PUBLIC ${sqlite_SOURCE_DIR})
target_compile_definitions(meowy_sqlite PRIVATE
	SQLITE_THREADSAFE=1 SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_DQS=0 SQLITE_OMIT_LOAD_EXTENSION
	SQLITE_OMIT_DEPRECATED SQLITE_OMIT_SHARED_CACHE SQLITE_OMIT_PROGRESS_CALLBACK SQLITE_OMIT_AUTOINIT
	SQLITE_MAX_EXPR_DEPTH=0 SQLITE_USE_ALLOCA SQLITE_WIN32_MALLOC)
if(MSVC)
	set_property(TARGET meowy_sqlite PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	target_compile_options(meowy_sqlite PRIVATE /W0 /utf-8)
endif()

add_library(meowy SHARED
	src/module.cpp
	src/crash_reports.cpp
	src/hardware.cpp
	src/engine_patches.cpp
	src/lua_lookup.cpp
	src/hitch_sampler.cpp
	src/lua_find.cpp
	src/font_loads.cpp
	src/file_probes.cpp
	src/read_ahead.cpp
	src/lua_profile.cpp
	src/steam_trace.cpp
	src/workshop_fast.cpp
	src/shader_count.cpp
	src/client_db.cpp
	src/dxvk.cpp
	src/fs_cache.cpp
	src/prewarm.cpp
	src/pak_cache.cpp
	src/console_capture.cpp
	src/server_query.cpp
	src/server_index.cpp
	src/steam_health.cpp
	src/net_http.cpp
	src/steam_ugc.cpp
	src/storage.cpp
	src/gma_check.cpp
	src/fastdl_misses.cpp
	src/content_advert.cpp
	src/server_gate.cpp
	src/discord_ipc.cpp
	src/loading_screen.cpp
	src/loading_webview.cpp
	src/connect_watch.cpp
	src/server_grants.cpp
	src/server_rep.cpp
	src/steam_ticket.cpp
	src/data_sandbox.cpp
	src/file_util.cpp
	src/notify.cpp
	src/notify_catalogue.cpp
	src/policy.cpp
	src/updater.cpp
	src/pack_versions.cpp
	src/notify_toast.cpp
	src/timeline.cpp
	src/timeline_steam.cpp
	src/party_steam.cpp
	src/resilience.cpp
	src/resilience_net.cpp
	src/config_backup.cpp
	src/apps_entry.cpp
	src/doctor.cpp
	src/mouse_confine.cpp
	src/audio_watch.cpp
	src/launcher_pipe.cpp
	src/startup_hook.cpp
	src/multicore.cpp)
target_include_directories(meowy PRIVATE ${gmod_module_base_SOURCE_DIR}/include)
if(WIN32)
	target_link_libraries(meowy PRIVATE meowy_sqlite)
	target_link_libraries(meowy PRIVATE msimg32 shlwapi winhttp ws2_32 shell32 bcrypt)   # GradientFill and file streams for the loading screen; HTTPS for the server list
	# Notifications: WinRT toasts (RoGetActivationFactory, HSTRINGs) and the
	# bundled icons (src/meowy.rc).
	target_sources(meowy PRIVATE src/meowy.rc)
	target_link_libraries(meowy PRIVATE runtimeobject)

	# Microsoft's WebView2 SDK (headers and the static loader, so there's no
	# extra DLL to ship), pinned by hash: the loading screen's web page.
	FetchContent_Declare(webview2
		URL https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.2903.40
		URL_HASH SHA256=ef128016dd1e51c59178c827ed5b8aa3322c57afa8675d930f8109505542ad74
		DOWNLOAD_NAME webview2-1.0.2903.40.zip
		DOWNLOAD_EXTRACT_TIMESTAMP TRUE
		SOURCE_SUBDIR do-not-build)
	FetchContent_MakeAvailable(webview2)
	if(CMAKE_SIZEOF_VOID_P EQUAL 8)
		set(MEOWY_WV2_ARCH x64)
	else()
		set(MEOWY_WV2_ARCH x86)
	endif()
	target_include_directories(meowy PRIVATE ${webview2_SOURCE_DIR}/build/native/include)
	target_link_libraries(meowy PRIVATE ${webview2_SOURCE_DIR}/build/native/${MEOWY_WV2_ARCH}/WebView2LoaderStatic.lib)

	# DXVK 3.1.1 (zlib licence), pinned by the SHA-256 of GitHub's release file
	# and of the one file the pack carries, x64/d3d9.dll: the opt-in Vulkan
	# renderer (src/dxvk.h). 64-bit only. LZMS-packed by tools/blob/pack_blob.cpp
	# (7.3 MB as a file) and carried as a resource of gmcl_meowy_win64.dll.
	if(CMAKE_SIZEOF_VOID_P EQUAL 8)
		FetchContent_Declare(dxvk
			URL https://github.com/doitsujin/dxvk/releases/download/v3.1.1/dxvk-3.1.1.tar.gz
			URL_HASH SHA256=40565b4a724aadc4433fa4e010b4b23916d9b1f1baeee64e17186db94f54e608
			DOWNLOAD_NAME dxvk-3.1.1.tar.gz
			DOWNLOAD_EXTRACT_TIMESTAMP TRUE
			SOURCE_SUBDIR do-not-build)
		FetchContent_MakeAvailable(dxvk)
		set(MEOWY_DXVK_DLL ${dxvk_SOURCE_DIR}/x64/d3d9.dll)
		file(SHA256 ${MEOWY_DXVK_DLL} MEOWY_DXVK_SHA256)
		if(NOT MEOWY_DXVK_SHA256 STREQUAL "c126316f7478eaff1ad8087702eda5930f2400187b9c8b3592219c34f6632780")
			message(FATAL_ERROR "DXVK's x64/d3d9.dll isn't the pinned one (${MEOWY_DXVK_SHA256}); src/dxvk.h kDllSha256 must match it")
		endif()
		add_executable(meowy_pack_blob tools/blob/pack_blob.cpp)
		set(MEOWY_DXVK_BLOB ${CMAKE_BINARY_DIR}/dxvk_d3d9.lzms)
		add_custom_command(OUTPUT ${MEOWY_DXVK_BLOB}
			COMMAND meowy_pack_blob ${MEOWY_DXVK_DLL} ${MEOWY_DXVK_BLOB}
			DEPENDS meowy_pack_blob ${MEOWY_DXVK_DLL}
			COMMENT "Packing DXVK's d3d9.dll")
		file(WRITE ${CMAKE_BINARY_DIR}/dxvk_blob.rc
			"#include \"${CMAKE_SOURCE_DIR}/src/resource.h\"\nIDR_DXVK_D3D9 RCDATA \"${MEOWY_DXVK_BLOB}\"\n")
		add_custom_target(meowy_dxvk_blob DEPENDS ${MEOWY_DXVK_BLOB})
		# The pack's d3d9.dll (src/dxvk_shim, src/dxvk_boot.h): what goes next to
		# gmod.exe as d3d9.dll and loads DXVK, or Windows' own after starts that
		# never reached the menu. One folder for every configuration (the $<0:>
		# keeps the generator from adding one), so the .rc can name the file.
		add_library(meowy_dxvk_shim SHARED src/dxvk_shim/shim.cpp)
		set(MEOWY_DXVK_SHIM ${CMAKE_BINARY_DIR}/dxvk_shim/meowy_d3d9_shim.dll)
		set_target_properties(meowy_dxvk_shim PROPERTIES
			OUTPUT_NAME meowy_d3d9_shim
			RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/dxvk_shim$<0:>")
		if(MSVC)
			set_property(TARGET meowy_dxvk_shim PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
			target_compile_options(meowy_dxvk_shim PRIVATE /W4 /utf-8)
		endif()
		file(APPEND ${CMAKE_BINARY_DIR}/dxvk_blob.rc "IDR_DXVK_SHIM RCDATA \"${MEOWY_DXVK_SHIM}\"\n")
		set_source_files_properties(${CMAKE_BINARY_DIR}/dxvk_blob.rc PROPERTIES OBJECT_DEPENDS "${MEOWY_DXVK_BLOB};${MEOWY_DXVK_SHIM}")
		target_sources(meowy PRIVATE ${CMAKE_BINARY_DIR}/dxvk_blob.rc)
		add_dependencies(meowy meowy_dxvk_blob meowy_dxvk_shim)
		target_compile_definitions(meowy PRIVATE MEOWY_DXVK_BLOB=1)
	endif()
endif()


if(MSVC)
	# Static CRT: players don't need a VC++ redistributable installed.
	set_property(TARGET meowy PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	target_compile_options(meowy PRIVATE /W4 /utf-8 /MP)
endif()

# GMod looks for gmcl_<name>_<platform>.dll in garrysmod/lua/bin.
if(WIN32)
	if(CMAKE_SIZEOF_VOID_P EQUAL 8)
		set(MEOWY_SUFFIX win64)
	else()
		set(MEOWY_SUFFIX win32)
	endif()
elseif(CMAKE_SIZEOF_VOID_P EQUAL 8)
	set(MEOWY_SUFFIX linux64)
else()
	set(MEOWY_SUFFIX linux)
endif()
set_target_properties(meowy PROPERTIES
	PREFIX ""
	OUTPUT_NAME "gmcl_meowy_${MEOWY_SUFFIX}"
	SUFFIX ".dll")

# Start-up stub: GMod's menu state only loads gmsv_ modules, so this small
# DLL is what lua/includes/menu.lua requires; it loads gmcl_meowy (src/boot).
if(WIN32)
	# data_sandbox too: the stub puts garrysmod/data right even when the pack doesn't start.
	add_library(meowy_boot SHARED src/boot/boot.cpp src/boot/boot.rc src/data_sandbox.cpp src/file_util.cpp src/pack_versions.cpp)
	target_link_libraries(meowy_boot PRIVATE bcrypt)
	target_include_directories(meowy_boot PRIVATE ${gmod_module_base_SOURCE_DIR}/include)
	if(MSVC)
		set_property(TARGET meowy_boot PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
		target_compile_options(meowy_boot PRIVATE /W4 /utf-8 /MP)
	endif()
	set_target_properties(meowy_boot PROPERTIES
		PREFIX ""
		OUTPUT_NAME "gmsv_meowy_boot_${MEOWY_SUFFIX}"
		SUFFIX ".dll")
endif()

# The tests (tests/*_smoke.cpp), each a small program that needs no game:
#   cmake -S . -B buildtest -A x64 -DMEOWY_BUILD_TESTS=ON
#   cmake --build buildtest --config Release --parallel
#   pwsh tests/run_smokes.ps1 -Build buildtest
# One build tree gives the DLLs and every test, so CI configures once per
# architecture. The pack's sources the tests use are compiled once, into
# meowy_testlib; a test links what it needs from it. The DLLs above are built
# from their own sources exactly as before: nothing shipped comes from the
# test library.
option(MEOWY_BUILD_TESTS "Build the tests in tests/ (the *_smoke programs)" OFF)
if(MEOWY_BUILD_TESTS AND WIN32)
	add_library(meowy_testlib STATIC
		src/apps_entry.cpp
		src/audio_watch.cpp
		src/config_backup.cpp
		src/console_capture.cpp
		src/content_advert.cpp
		src/crash_reports.cpp
		src/data_sandbox.cpp
		src/discord_ipc.cpp
		src/doctor.cpp
		src/file_util.cpp
		src/font_loads.cpp
		src/file_probes.cpp
		src/read_ahead.cpp
		src/lua_profile.cpp
		src/steam_trace.cpp
		src/workshop_fast.cpp
		src/shader_count.cpp
		src/client_db.cpp
		src/dxvk.cpp
		src/fs_cache.cpp
		src/hardware.cpp
		src/launcher_pipe.cpp
		src/hitch_sampler.cpp
		src/lua_find.cpp
		src/lua_lookup.cpp
		src/mouse_confine.cpp
		src/multicore.cpp
		src/net_http.cpp
		src/notify.cpp
		src/notify_catalogue.cpp
		src/pack_versions.cpp
		src/pak_cache.cpp
		src/party_steam.cpp
		src/policy.cpp
		src/prewarm.cpp
		src/resilience.cpp
		src/resilience_net.cpp
		src/server_gate.cpp
		src/server_index.cpp
		src/steam_health.cpp
		src/server_query.cpp
		src/server_grants.cpp
		src/server_rep.cpp
		src/storage.cpp
		src/gma_check.cpp
		src/fastdl_misses.cpp
		src/connect_watch.cpp
		src/startup_hook.cpp
		src/steam_ticket.cpp
		src/timeline.cpp
		src/timeline_steam.cpp
		src/updater.cpp)
	target_compile_definitions(meowy_testlib PRIVATE _CRT_SECURE_NO_WARNINGS)   # server_rep.cpp's _wfopen
	target_link_libraries(meowy_testlib PUBLIC meowy_sqlite bcrypt winhttp ws2_32 advapi32 gdi32 shell32)
	target_include_directories(meowy_testlib PRIVATE ${gmod_module_base_SOURCE_DIR}/include)
	if(MSVC)
		set_property(TARGET meowy_testlib PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
		target_compile_options(meowy_testlib PRIVATE /W4 /utf-8 /MP)
	endif()

	# meowy_smoke(<name> [SCRATCH] [MANUAL] [SOURCES <file>...] [LIBS <lib>...])
	#   tests/<name>.cpp, linked with meowy_testlib. SCRATCH: it takes an empty
	#   folder as its argument. MANUAL: built, never run by tests/run_smokes.ps1
	#   (it needs a device, an app or a person). SOURCES: files of its own that
	#   aren't in the library.
	set(MEOWY_SMOKES "")
	function(meowy_smoke name)
		cmake_parse_arguments(S "SCRATCH;MANUAL" "" "SOURCES;LIBS" ${ARGN})
		add_executable(${name} tests/${name}.cpp ${S_SOURCES})
		target_link_libraries(${name} PRIVATE meowy_testlib ${S_LIBS})
		if(MSVC)
			set_property(TARGET ${name} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
			target_compile_options(${name} PRIVATE /W4 /utf-8)
		endif()
		if(NOT S_MANUAL)
			if(S_SCRATCH)
				set(kind scratch)
			else()
				set(kind plain)
			endif()
			set(MEOWY_SMOKES "${MEOWY_SMOKES}${name} ${kind}\n" PARENT_SCOPE)
		endif()
	endfunction()

	# By hand (not run in CI): they need the Discord app, sound devices, a GPU, or eyes.
	meowy_smoke(ipc_smoke MANUAL)                 # ipc_smoke <client id> [seconds]
	meowy_smoke(audio_watch_smoke MANUAL)         # audio_watch_smoke [seconds to watch]
	meowy_smoke(doctor_smoke MANUAL)              # PC doctor's native facts
	meowy_smoke(notify_manual MANUAL              # a real toast (tests/NOTIFY_MANUAL.md)
		SOURCES src/notify_toast.cpp src/meowy.rc LIBS runtimeobject)

	meowy_smoke(apps_entry_smoke)                 # the installed-apps entry's version (scratch HKCU key)
	meowy_smoke(config_backup_smoke SCRATCH)      # copies of config.cfg: one per change, the newest 10
	meowy_smoke(console_capture_smoke)            # the console capture's lines
	meowy_smoke(content_advert_smoke)             # the meowy_content rule in A2S_RULES [a.b.c.d:port to ask for real]
	meowy_smoke(discord_switch_smoke)             # the player's Discord status switch
	meowy_smoke(file_probes_bench MANUAL)           # file_probes_bench <scratch folder>: what one answered check costs
	meowy_smoke(file_probes_smoke SCRATCH)          # the game's file checks answered from folder listings
	meowy_smoke(read_ahead_smoke)             # small sequential reads answered from a window read ahead
	meowy_smoke(lua_profile_smoke)            # a join's client Lua by file: chunk names, owners, the top list
	meowy_smoke(font_loads_smoke SCRATCH)         # the font pass's gdi32 loads, on its own imports and a real font
	meowy_smoke(client_db_smoke SCRATCH)            # cl.db switched to WAL and back, through SQLite, on real databases
	meowy_smoke(dxvk_smoke SCRATCH)                 # the Vulkan renderer switch: its files in a throwaway game folder, the crash guard
	target_compile_definitions(dxvk_smoke PRIVATE "MEOWY_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\"")   # the installer's copy of its values
	if(MEOWY_DXVK_BLOB)   # 64-bit: the packed DLL itself, unpacked and put in
		add_dependencies(dxvk_smoke meowy_dxvk_blob meowy_dxvk_shim)
		target_compile_definitions(dxvk_smoke PRIVATE "MEOWY_DXVK_BLOB_PATH=\"${MEOWY_DXVK_BLOB}\"" "MEOWY_DXVK_SHIM_PATH=\"${MEOWY_DXVK_SHIM}\"")
	endif()
	meowy_smoke(shader_count_smoke SCRATCH LIBS d3d9)         # the opt-in shader counter; its device part is skipped without a GPU
	meowy_smoke(shader_warm_experiment MANUAL LIBS d3d9 d3dcompiler)   # shader_warm_experiment [pairs] [seed] [mode]: what the Direct3D 9 driver reuses
	meowy_smoke(fs_cache_watch_race MANUAL)         # fs_cache_watch_race <scratch folder> [rounds]: how soon the download watch sees a file
	meowy_smoke(fs_cache_smoke SCRATCH)           # the missing-file cache's rules against real folders
	meowy_smoke(hitch_sampler_smoke)            # what a long frame was doing: the stack scan, and a live run
	meowy_smoke(info_smoke)                       # hardware profile and crash-dump faults [GarrysMod folder]
	meowy_smoke(launcher_pipe_smoke)              # the Meowy Launcher's pipe, the pack's end
	meowy_smoke(lua_find_smoke)                   # fast file.Find on a fake table [GarrysMod folder] [stub file]
	meowy_smoke(lua_lookup_smoke)                 # fast Lua lookup on a fake table [GarrysMod folder] [stub file]
	meowy_smoke(mouse_confine_smoke)              # when the mouse is held inside the game (no real clipping)
	meowy_smoke(multicore_smoke SCRATCH)          # multicore's managed flag and the crash guard's write at exit
	meowy_smoke(notify_catalogue_smoke)           # the signed notification catalogue
	meowy_smoke(notify_smoke SCRATCH)             # meowy.Notify's rules
	meowy_smoke(pak_cache_smoke)                  # the LZMA pak cache, with a stand-in decoder
	meowy_smoke(party_smoke)                      # parties' rules, no Steam
	meowy_smoke(policy_smoke SCRATCH)             # the signed policy: parsing, keys, only-stricter ops key, keeping
	meowy_smoke(prewarm_smoke SCRATCH)            # join pre-warm: lists, recording, a warm run on scratch files
	meowy_smoke(probe_smoke)                      # connection resilience's A2S probe [a.b.c.d:port]
	meowy_smoke(sandbox_smoke SCRATCH)            # the per-server data folder, against a throwaway GarrysMod folder
	meowy_smoke(server_grants_smoke)            # a player's per-server grants: the rules and the file's text
	meowy_smoke(server_query_smoke)               # server lists from Steam: the filters passed on
	meowy_smoke(session_smoke SCRATCH)            # the rejoin-after-a-crash session file
	meowy_smoke(startup_hook_smoke)               # the start-up line in menu.lua
	meowy_smoke(steam_health_smoke)               # Steam's workshop log: skipping GMod's items since it started [--live]
	meowy_smoke(storage_smoke SCRATCH)            # folder sizes: files summed through subfolders
	meowy_smoke(gma_check_smoke SCRATCH)          # whole, cut short and broken .gma files [--real <file or folder>]
	meowy_smoke(fastdl_misses_smoke)              # files a server never delivers: statuses, the record, when a file is skipped
	meowy_smoke(steam_ticket_smoke)               # the report's Steam ticket [--live <GarrysMod folder>]
	meowy_smoke(timeline_smoke)                   # meowy.TimelineEvent's rules, no Steam
	meowy_smoke(updater_smoke SCRATCH)            # the signed updater: documents, who takes them, the stub's versions

	# What tests/run_smokes.ps1 runs: "<name> scratch|plain" per line.
	file(WRITE "${CMAKE_BINARY_DIR}/smokes.txt" "${MEOWY_SMOKES}")
endif()
