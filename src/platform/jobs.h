#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { OP_COPY, OP_MOVE, OP_TRASH, OP_DELETE, OP_RENAME, OP_MKDIR, OP_NEW_FILE, OP_COMPRESS, OP_DECOMPRESS, OP_EMPTY_TRASH, OP_UNDO, OP_REDO } Operation;
typedef struct {
    bool busy, cancelled;
    uint64_t files, bytes;
    int completed, total; // top-level selection, independent of recursive file counts
    char message[512], error[1024];
    const char *restored; // Completed single-item replay, valid until the next job.
} Progress;

// Call start/shutdown from the owner thread. Arguments are copied before start
// returns. Destination is a directory for copy/move, an exact path for rename
// and file or directory creation. Only submit OP_DELETE or OP_EMPTY_TRASH after explicit confirmation.
bool jobs_start(Operation op, const char **sources, int count, const char *destination);
void jobs_cancel(void);
Progress jobs_progress(void);
void jobs_shutdown(void);

// Pull paths lazily on the worker from a retained immutable selection.
// Each path remains valid until the next call. On success the worker owns ctx.
bool jobs_start_stream(Operation op, void *ctx, const char *(*next)(void *), void (*release)(void *),
                       int count, const char *destination);
