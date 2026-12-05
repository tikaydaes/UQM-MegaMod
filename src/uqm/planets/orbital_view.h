/*
 *  Precursor Orbital Mechanics Renderer, Vector Flagship, Minimap & HUD
 */

#ifndef UQM_PLANETS_ORBITAL_VIEW_H_
#define UQM_PLANETS_ORBITAL_VIEW_H_

#include "orbital_sim.h"

#if defined(__cplusplus)
extern "C" {
#endif

typedef struct
{
	double cam_x, cam_y;       /* Main viewport camera center in OU */
	double cam_zoom;           /* Dynamic proximity zoom in SD pixels per OU */
	double map_cx, map_cy;     /* Smoothed minimap center in OU */
	double map_radius;         /* Smoothed minimap half-span in OU */
	BOOLEAN full_map_open;     /* Toggled by M / KEY_MENU_TOGGLEMAP */
	DWORD frame_tick;          /* For subtle thruster flicker & animations */
} ORBITAL_VIEW_STATE;

extern ORBITAL_VIEW_STATE OrbitalView;

void OrbitalView_Init (void);
void OrbitalView_ToggleFullMap (void);

/* Convert between world OU and main viewport canvas pixels */
void OrbitalView_WorldToScreen (double wx, double wy, int *sx, int *sy);
void OrbitalView_ScreenToWorld (int sx, int sy, double *wx, double *wy);
double OrbitalView_PixelsPerOU (void);
double OrbitalView_MaxPixelsPerOU (void);

/* Render complete inner-space frame into current SpaceContext */
void OrbitalView_DrawFrame (void);

/* Mouse click handling on PiP minimap, full tactical map, and main viewport */
void OrbitalView_HandleMouse (void);

#if defined(__cplusplus)
}
#endif

#endif /* UQM_PLANETS_ORBITAL_VIEW_H_ */
