/* SPDX-License-Identifier: MIT */
#pragma once
#include <libweston/plugin-registry.h>
#include <stdint.h>
#define PAIRED_OUTPUT "l540x-fixed-panel-v1"
struct paired_output {
    int fd[2];
    unsigned slot;
    unsigned blank;
    uint64_t rendered, submitted;
};
struct paired_api { struct paired_output *link; };
