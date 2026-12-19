// heap.c: the game's allocator, opt-in (heapfix_on.txt). heap_trim() is in base.h.
#pragma once
int heap_install(void);         // 1 on, 0 not installed (logged why)
void heap_thread_exit(void);    // DLL_THREAD_DETACH: the thread's cached blocks go back; nothing when the part is off
int heap_game_started(void);    // 1: the game's dlmalloc has been used (its start-up code ran); 0 also when that code is not the known one
