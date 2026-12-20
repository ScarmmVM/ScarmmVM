#ifndef BOX_H
#define BOX_H

#include "scumm.h"

#define INVALID_BOX     255
#define BOX_XFLIP       0x08
#define BOX_YFLIP       0x10
#define BOX_PLAYERONLY  0x20
#define BOX_LOCKED      0x40
#define BOX_INVISIBLE   0x80

typedef struct { int x, y; } BoxPt;
typedef struct { BoxPt ul, ur, lr, ll; } BoxCoords;

int  box_num(void);
int  box_get_flags(int box);
int  box_get_mask(int box);
int  box_get_scale(int box, int x, int y);
int  box_raw_scale(int box);
BoxCoords box_coords(int box);
u32  box_closest_pt(BoxCoords b, int x, int y, int *ox, int *oy);
int  box_quick_reject(BoxCoords b, int x, int y, int threshold);
int  box_next(int from, int to);
int  box_find_path_towards(Actor *a, int box1, int box2, int box3, int *fx, int *fy);

#endif
