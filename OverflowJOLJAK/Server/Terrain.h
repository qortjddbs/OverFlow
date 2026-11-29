#pragma once
#include "Common.h"

void TestPlanet();
float ground_value(float x, float y, float z);
bool find_surface(float x, float y, float z, float dx, float dy, float dz, float max_dist,
    float& out_x, float& out_y, float& out_z);
bool snap_to_ground(float& x, float& y, float& z);
void handle_terrain_edit(SESSION* editor, const cs_packet_terrain_edit* pkt);
void broadcast_terrain_dig(SESSION* editor, const cs_packet_dig* pkt);
void broadcast_terrain_build(SESSION* editor, const cs_packet_build* pkt);
void send_terrain_edit_list(SESSION* p);