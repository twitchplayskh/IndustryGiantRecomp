#ifndef DISPLAY_H
#define DISPLAY_H
/* the virtual screen the game sees, and the monitor it is shown on (display.c) */
typedef struct {
    int mx, my, rw, rh;   /* monitor origin and size, real pixels */
    int vw, vh;           /* the game's screen */
    double s;             /* real pixels per game pixel */
} DispState;
extern DispState g_disp;
void disp_ini_path(char *p);
void disp_size_for(int h, int *vw, int *vh);
void disp_callback_args(u32 *a);
#endif
