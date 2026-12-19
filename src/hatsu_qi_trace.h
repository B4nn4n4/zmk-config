/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdint.h>

#define HATSU_QI_TRACE_SIZE 10
void hatsu_qi_trace_read(uint8_t out[HATSU_QI_TRACE_SIZE]);
