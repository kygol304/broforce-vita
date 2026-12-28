#pragma once
void loading_start(void);
void loading_frame(int game_visible);
void loading_step(int step);     /* 0 console, 1 engine, 2 scripts, 3 data, 4 done */
