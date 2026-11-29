#pragma once
#include "Common.h"

bool send_packet(SESSION* target, const void* pkt, int size);
void error_display(const char* msg, int err_no);
unsigned int get_physical_core_count();
void worker_thread();
void accept_loop();