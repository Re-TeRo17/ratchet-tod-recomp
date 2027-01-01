/* Pictures of the teleport window (F5): teleport_pics\<level>\<point>.jpg next to the game. They show the player's own game, so
 * they are made on the player's PC and are not part of the source: one is taken by itself the first time a point is reached, or
 * the window's button visits every point of the level. Render thread only, except tp_pic_grab's file, written on a worker. */
#pragma once
#include "imgui.h"
#include <string>

void        tp_pic_frame();                                               /* once a frame inside NewFrame / Render */
bool        tp_pic_get(const std::string& level, const std::string& point, ImTextureRef* out);   /* false: no picture (yet) */
bool        tp_pic_exists(const std::string& level, const std::string& point);
bool        tp_pic_refused();                                             /* once: the last grab was dark or in a film and was not kept */
void        tp_pic_forget_all();                                          /* window closed: frees the textures */
bool        tp_pic_grab(const std::string& level, const std::string& point);      /* the next frame; false: busy, ask again */
bool        tp_pic_busy();                                                /* a grab is still being written */
bool tp_pic_dying();   /* some textures are still to be freed: tp_pic_frame wants a few more frames */
const char* tp_level_title(const char* folder);                           /* "metropolis" -> "Metropolis, Kerwan" */
std::string tp_point_title(const char* volume);                           /* "Enemy2Seg_ContinuePoint_Pos_1" -> "Enemy 2 section, checkpoint 1" */
