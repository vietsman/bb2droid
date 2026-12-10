// SPDX-License-Identifier: Apache-2.0
// Copyright The bb2droid Authors
/* Host test of q20-emmc-init's map reader: the unchanged source with main renamed, read_map() on one file. */
#define _GNU_SOURCE
static const char *test_map_path;
#define MAP_PATH test_map_path
#define main emmc_init_main
#include "../q20-emmc-init.c"
#undef main

int main(int argc, char **argv)
{
    int rc;

    if (argc != 2)
        return 2;
    test_map_path = argv[1];
    rc = read_map();
    printf("rc=%d extents=%d system=%llu vendor=%llu userdata=%llu firmware=%llu\n", rc, n_extents,
           (unsigned long long)file_bytes[0], (unsigned long long)file_bytes[1],
           (unsigned long long)file_bytes[2], (unsigned long long)file_bytes[3]);
    return 0;
}
