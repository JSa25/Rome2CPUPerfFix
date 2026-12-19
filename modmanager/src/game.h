// The two games this source builds for. -DROME2 = Total War: ROME II; without it Total War: ATTILA (32-bit and Sol
// Invictus's 64-bit Attila). Everything that differs between the games is in this file or behind HAS64.
#ifdef ROME2
#define GAME_EXE "Rome2.exe"
#define GAME_FOLDER "Total War Rome II"          // steamapps\common\<this>
#define GAME_SHORT "Rome 2"
#define GAME_LONG "Total War: ROME II"
#define APP_ID "214950"
#define ENGINE_ITEM "3826423359"                 // the engine fix's Workshop item; it carries the Mod Manager too
#define FIX_INI "rome2fix.ini"
#define FIX_LOG "rome2fix.log"
#define FIX_MARK "Rome2CPUPerfFix-version:"
#define FIX_NAME "Rome 2 Engine Performance Fix"
#define APPDATA_FOLDER "The Creative Assembly\\Rome2"
#define OWN_MOVIE_PACK "movies_rome2.pack"       // CA's videos: a movie pack the game's manifest.txt leaves out
#define HAS64 0
enum { AD_PERF, AD_UPSCALE, N_ADDONS };
static const unsigned long long g_addon_ws[N_ADDONS] = {3826423359ULL, 3829642665ULL};
static const char *const g_addon_name[N_ADDONS] = {"Engine performance fix", "Upscaling and frame generation"};
#else
#define GAME_EXE "Attila.exe"
#define GAME_FOLDER "Total War Attila"
#define GAME_SHORT "Attila"
#define GAME_LONG "Total War: ATTILA"
#define APP_ID "325610"
#define ENGINE_ITEM "3824249154"
#define FIX_INI "heapfix.ini"
#define FIX_LOG "heapfix.log"
#define FIX_MARK "AttilaCPUPerfFix-version:"
#define FIX_NAME "Attila Engine Performance Fix"
#define APPDATA_FOLDER "The Creative Assembly\\Attila"
#define HAS64 1
#define SOL_ITEM 3834958414ULL                   // 64-bit Attila on the Workshop
#define SOL_TESTED_MAJOR 1                       // 64-bit Attila versions driven from this window; a newer one opens its own
#define SOL_TESTED_MINOR 3
enum { AD_PERF, AD_UPSCALE, AD_SHARP, N_ADDONS };
static const unsigned long long g_addon_ws[N_ADDONS] = {3824249154ULL, 3828791891ULL, 3845260607ULL};
static const char *const g_addon_name[N_ADDONS] = {"Engine performance fix", "Upscaling and frame generation", "Sharp 4K Interface"};
#endif
#define DISCORD_URL "https://discord.gg/cSAJeNUWZ3"   // JGdaCaesar's Discord: bug reports
#define TITLE "Total War Mod Manager"
#define LMARK "AttilaLauncher-version:"          // the engine fix DLLs of both games tell this exe from CA's launcher by it
