#pragma once
// Blood 0.0.23 does not emit a header with --emit-ir. Keep this small ABI
// in sync with the declarations emitted by the Unix static library build.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

int32_t wb_main(void);
uint32_t wb_cells(const uint8_t *bytes, size_t bytes_len, uint8_t *cells, size_t cells_len);
uint32_t wb_marks(const uint8_t *query, size_t query_len, const uint8_t *name, size_t name_len,
                  uint32_t *positions, size_t positions_len);
bool wb_score(const uint8_t *names, size_t names_len, const uint32_t *offsets, size_t offsets_len,
              const uint8_t *query, size_t query_len, int32_t *scores, size_t scores_len);
uint32_t wb_path_marks(const uint8_t *query, size_t query_len, const uint8_t *path, size_t path_len,
                       uint32_t *positions, size_t positions_len);
bool wb_rank(const uint8_t *paths, size_t paths_len, const uint32_t *offsets, size_t offsets_len,
             const uint32_t *leaves, size_t leaves_len, const uint8_t *query, size_t query_len,
             int32_t *scores, size_t scores_len);
int32_t blood_thread_enter(void);
void blood_thread_leave(void);
int32_t blood_last_trap_code(void);
const char *blood_last_trap_msg(void);
