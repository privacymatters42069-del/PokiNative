// Adapted from MacNativeGames games/totk/runtime/fs_host.h @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors).
// The nn::fs host layer: the read-only RomFS (romfs.c) and writable save, temporary and
// cache storage under the profile directory (fs_host.c). Both register their nn::fs overrides with HOST_OVERRIDE;
// this header is what the two files and the probe share.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

// ---- nn::fs results
#define FS_R_PATH_NOT_FOUND 0x202u
#define FS_R_ALREADY_EXISTS 0x402u
#define FS_R_NOT_EMPTY 0x1002u
#define FS_R_UNSUPPORTED_OPEN 0x6402u    // RomFS: any open mode but read
#define FS_R_INVALID 0xe402u             // RomFS: bad handle, offset or argument
#define FS_R_TARGET_NOT_FOUND 0x7d402u
#define FS_R_INVALID_ARGUMENT 0x2ee202u
#define FS_R_INVALID_PATH 0x2ee602u
#define FS_R_OPEN_MODE 0x307402u
#define FS_R_APPEND_REQUIRED 0x2f5e02u

enum { FS_OPEN_READ = 1, FS_OPEN_WRITE = 2, FS_OPEN_APPEND = 4 };   // nn::fs::OpenMode
enum { FS_ENTRY_DIRECTORY = 0, FS_ENTRY_FILE = 1 };                 // nn::fs::DirectoryEntryType

// ---- romfs.c
// Handles 0x1_0000_0000 + j; host storage uses 0x2_0000_0000 + j (files) and 0x3_0000_0000 + j (directories).
#define ROMFS_HANDLE_BASE 0x100000000ull
int romfs_owns(const char *path);                          // path is on the mounted RomFS ("<mount>:...")
int romfs_handle(uint64_t h);                              // h is a RomFS file handle
uint32_t romfs_mount(const char *name);                    // nn::fs::MountRom; a second name is fatal
uint32_t romfs_open(uint64_t *out, const char *path, int mode);
uint32_t romfs_read(uint64_t *out, uint64_t h, int64_t offset, void *buffer, uint64_t size);
uint32_t romfs_size(int64_t *out, uint64_t h);
void romfs_close(uint64_t h);
void romfs_warmup_save(void);
uint32_t romfs_entry_type(int *out, const char *path);
uint64_t romfs_file_count(void);                           // files in the index (fs_init first)
const char *romfs_entry(uint64_t i, uint64_t *offset, uint64_t *size);   // path, image offset and size of index row i
const char *romfs_image_path(void);                        // the romfs.bin path fs_init opened
size_t romfs_overlay_count(void);
const char *rt_mod_pack(void);                             // TOTK_MOD_PACK's name (pokinative.exe --mod NAME), NULL = none
const char *romfs_mod_pack_dir(void);                      // mods/<name> next to romfs-index.bin (fs_init first), or NULL
int romfs_xbox_prompts_ready(void);                        // romfs-patches-xbox was there at start
int romfs_xbox_prompts_active(void);                       // and was loaded (pad_layout = xbox_prompts at start)
const char *romfs_overlay(size_t k, const char **file, uint64_t *size, int *is_added);   // RomFS path of overlay k
void fs_trace(const char *what, const char *path);         // TOTK_TRACE=fs: one line per open

// ---- fs_host.c
void fs_host_set_profile(const char *dir);                 // profile directory; before the first storage mount only
                                                           // (default rt_config()->profile)
int fs_save_busy(void);                                    // a save is being written: a save file open for writing,
                                                           // or save data changed in the last 3 s and not committed
int fs_aoc_indices(int *out, int cap);                     // the player's add-on content indices (game/dlc/<n>)
int fs_profile_dir(char *out, size_t cap);                 // the profile folder (saves, team.json); 0 before it is set
void team_on_save(void);                                   // team.c: a save was committed (scans for the party)
// Save slots (TOTK_SAVE_SLOTS=1, fs_host.c "save slots"): slot 1 is the save as before, 2..FS_SLOTS beside it.
#define FS_SLOTS 8
#define FS_SLOT_NAME 48
typedef struct { int used, active, restorable; int64_t saved; char name[FS_SLOT_NAME]; } FsSlotInfo;
int fs_slots_enabled(void);                                // TOTK_SAVE_SLOTS was on at the first storage use
int fs_slot_active(void);                                  // the slot this process loads and saves (1 without slots)
int fs_savestate_dir(char *out, size_t cap);
int fs_slot_info(int n, FsSlotInfo *out);                  // 0 when slots are off or n is out of range
int fs_slot_rename(int n, const char *name);               // 0 on success
int fs_slot_copy(int n);                                   // this slot's newest save to slot n; 0 on success
int fs_slot_archive(int n, int restore);                   // active slot: close immediately on success for relaunch
int fs_slot_switch(int n);                                 // load slot n (a new game when empty) after a restart
int fs_slot_relaunch_pending(void);                        // the slot fs_slot_switch asked for, 0 none
void fs_save_flush(void);                                  // wait for a save Commit still running in the background;
                                                           // every exit path calls it before the process ends
