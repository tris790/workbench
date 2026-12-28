#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "jobs.h"
#include "native.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

// One writer per batch. The UI only contends for a short progress snapshot,
// never a directory traversal, allocation, error translation, or file handle.
static SDL_Thread *worker;
static SDL_SpinLock lock;
static SDL_AtomicInt stop;
static Progress visible;
static Progress state;
static Uint64 last_update;

static void publish(void) {
    SDL_LockSpinlock(&lock);
    visible = state;
    SDL_UnlockSpinlock(&lock);
}

Progress jobs_progress(void) {
    SDL_LockSpinlock(&lock);
    Progress snapshot = visible;
    SDL_UnlockSpinlock(&lock);
    return snapshot;
}

void jobs_cancel(void) {
    SDL_SetAtomicInt(&stop, 1);
}

static void join_worker(void) {
    jobs_cancel();
    if (worker) SDL_WaitThread(worker, NULL);
    worker = NULL;
    SDL_free((void *)state.restored);
    state.restored = NULL;
}

static bool stopped(void) {
    if (SDL_GetAtomicInt(&stop)) {
        state.cancelled = true;
        return true;
    }
    Uint64 now = SDL_GetTicks();
    if (now - last_update >= 40) {
        publish();
        last_update = now;
    }
    return false;
}

typedef enum { REGULAR, DIRECTORY, LINK, OTHER } Kind;
typedef struct Directory Directory;
typedef struct {
    Directory *parent;
    const char *name;
} Node;
typedef enum { MOVED, CROSS_VOLUME, FAILED } RenameResult;

enum { CHUNK = 512 * 1024 };
static unsigned char data[2][CHUNK];

#ifdef _WIN32
#include "jobs_windows.inc"
#else
#include "jobs_unix.inc"
#endif

typedef enum { COPY_TREE, VERIFY_REMOVE, VERIFY_ONLY, ERASE, DISCARD } Pass;

// Shared depth-first visitor. Never blindly remove a source tree after a copy. Each
// source leaf is independently compared against its published counterpart,
// then removed only if still identical. Concurrent additions stay at source.
static bool visit(Node from, Node to, Pass pass, unsigned depth) {
    if (depth > 384) return SDL_SetError("Directory tree too deep");
    if (pass != DISCARD && stopped()) return false;
    Meta meta;
    if (!inspect(from, &meta)) return false;
    bool ok = true;
    if (meta.kind == DIRECTORY) {
        Directory source = {0}, target = {0};
        if (!open_dir(from, &source, false)) return false;
        if (!is_open(&source, &meta)) {
            close_dir(&source);
            return SDL_SetError("Directory changed during operation");
        }
        if (pass == DISCARD) prepare_cleanup(&source);
        bool paired = pass == COPY_TREE || pass == VERIFY_REMOVE || pass == VERIFY_ONLY;
        if (pass == COPY_TREE) ok = make_dir(to, true);
        if (ok && paired) ok = open_dir(to, &target, false);
        if (ok) {
            const char *name;
            while ((ok = next_name(&source, &name)) && name) {
                if (!visit((Node){&source, name}, (Node){&target, name}, pass, depth + 1)) {
                    ok = false;
                    break;
                }
            }
            if (paired) close_dir(&target);
        }
        if (ok && pass == COPY_TREE) ok = finish_dir(to, &meta, &source);
        close_dir(&source);
    } else if (pass == COPY_TREE || pass == VERIFY_REMOVE || pass == VERIFY_ONLY) {
        if (meta.kind == OTHER) return SDL_SetError("Unsupported special file");
        ok = transfer(from, to, &meta, pass != COPY_TREE);
    }
    if (ok && pass != COPY_TREE && pass != VERIFY_ONLY) {
        if (pass != DISCARD && stopped()) return false;
        ok = erase_node(from, &meta, pass == DISCARD);
    }
    if (ok && (pass == COPY_TREE || pass == ERASE)) state.files++;
    return ok;
}

static bool paste(Node from, Directory *folder, bool move) {
    Node to = {folder, filename(from.name)};
    Meta meta;
    if (!inspect(from, &meta)) return false;
    if (meta.kind == DIRECTORY && !outside_tree(&meta, folder)) return false;
    if (move) {
        RenameResult result = rename_exclusive(from, to);
        if (result == MOVED) state.files++;
        if (result != CROSS_VOLUME) return result == MOVED;
    }
    if (move && !may_remove_tree(from)) return false;
    if (!available(to)) return false;

    // A private sibling is the only place partial files can exist. Publish
    // without replacement to cover collisions arriving during a slow copy.
    char temp[64];
    SDL_snprintf(temp, sizeof(temp), ".workbench2-%016llx-%08x",
                 (unsigned long long)SDL_GetPerformanceCounter(),
                 SDL_rand_bits_r(&(Uint64){SDL_GetPerformanceCounter()}));
    Node stage = {folder, temp};
    if (!make_dir(stage, true)) return false;
    Directory scratch;
    Meta created;
    if (!inspect(stage, &created)) return false;
    bool ok = open_dir(stage, &scratch, false);
    if (ok) {
        if (!is_open(&scratch, &created)) {
            close_dir(&scratch);
            return SDL_SetError("Staging directory replaced");
        }
        Node payload = {&scratch, "item"};
        ok = visit(from, payload, COPY_TREE, 0) && !stopped() && rename_exclusive(payload, to) == MOVED;
        if (!ok) {
            // Discard only the payload under our retained handle. Never walk the
            // public staging name again, as it may have been replaced.
            char why[512];
            SDL_strlcpy(why, SDL_GetError(), sizeof(why));
            if (!available(payload)) visit(payload, (Node){0}, DISCARD, 0);
            close_dir(&scratch);
            if (!erase_node(stage, &created, true))
                return SDL_SetError("%s (partial copy left in %s)", why, temp);
            return SDL_SetError("%s", why);
        }
        close_dir(&scratch);
    } else {
        remove_empty(stage);
        return false;
    }
    if (!erase_node(stage, &created, true)) return false;
    if (!move) return true;
    Meta still_here;
    if (!inspect(from, &still_here) || !same(&meta.info, &still_here.info))
        return SDL_SetError("Source replaced during copy");
    SDL_snprintf(state.message, sizeof(state.message), "Verifying %s", to.name);
    return visit(from, to, VERIFY_REMOVE, 0);
}

typedef struct {
    Operation op;
    int count;
    char **sources, *destination;
    void *ctx;
    const char *(*next)(void *);
    void (*release)(void *);
} Job;

static bool remote(const char *path) {
    return path && !strncmp(path, "mtp:/", 5);
}

static bool report_bytes(uint64_t bytes) {
    state.bytes += bytes;
    return !stopped();
}

#include "archives.inc"
#include "empty_trash.inc"
#include "history.inc"

void jobs_shutdown(void) {
    join_worker();
    clear_history();
}

static bool run_item(Job *job, Directory *folder, const char *path, char **recycled) {
    Node from = {NULL, path}, to = {NULL, job->destination};
    const char *leaf = filename(path);
    if (!*leaf || !strcmp(leaf, ".") || !strcmp(leaf, ".."))
        return SDL_SetError("Select a file or directory, not a root");
    if (remote(path) || remote(job->destination)) {
        if (job->op != OP_COPY || remote(path) == remote(job->destination))
            return SDL_SetError("Use Copy between a phone and local storage");
        if (!native_mtp_copy(path, job->destination, report_bytes)) return false;
        state.files++;
        return true;
    }
    switch (job->op) {
    case OP_UNDO:
    case OP_REDO:
    case OP_EMPTY_TRASH:
    case OP_DECOMPRESS:
    case OP_COMPRESS:
        break;
    case OP_COPY:
    case OP_MOVE:
        return paste(from, folder, job->op == OP_MOVE);
    case OP_TRASH: {
        TrashResult result = native_trash(path, recycled);
        if (result == TRASH_FAILED) return false;
        if (result == TRASH_DONE) {
            state.files++;
            return true;
        }
        SDL_snprintf(state.message, sizeof(state.message), "Deleting %s", leaf);
    }
        // fall through
    case OP_DELETE:
        return may_remove_tree(from) && visit(from, (Node){0}, ERASE, 0);
    case OP_RENAME:
        return rename_exclusive(from, to) == MOVED;
    case OP_NEW_FILE:
        return make_file(to);
    case OP_MKDIR:
        return make_dir(to, false);
    }
    return SDL_SetError("Unknown operation");
}

static void free_job(Job *job) {
    if (!job) return;
    free(job->sources);
    free(job->destination);
    free(job);
}

static const char *const verbs[] = {"Copying", "Moving", "Trashing", "Deleting", "Renaming",
                                    "Creating", "Creating", "Compressing", "Decompressing", "Emptying Trash",
                                    "Undoing", "Redoing"};

static int SDLCALL process(void *payload) {
    Job *job = payload;
    Directory folder;
    bool paste_job = job->op == OP_COPY || job->op == OP_MOVE;
    int failures = 0;
    bool local_target = paste_job && !remote(job->destination);
    bool replay = job->op == OP_UNDO || job->op == OP_REDO;
    FileBatch *batch = g_new0(FileBatch, 1);
    batch->op = job->op;
    if (replay) {
        if (!replay_batch(job->op == OP_REDO) && !state.cancelled) failures++;
    } else if (job->op == OP_EMPTY_TRASH || job->op == OP_COMPRESS || job->op == OP_DECOMPRESS) {
        g_autofree char *output = NULL;
        bool ok = job->op == OP_EMPTY_TRASH ? empty_trash() : archive_job(job, &output);
        if (ok && output) record_change(batch, output, output, &(Meta){0}, NULL);
        else if (job->op == OP_EMPTY_TRASH && (ok || state.files)) batch->barrier = true;
        if (!ok && !state.cancelled) {
            SDL_strlcpy(state.error, SDL_GetError(), sizeof state.error);
            failures++;
        }
    } else if (local_target && !open_dir((Node){NULL, job->destination}, &folder, true)) {
        SDL_snprintf(state.error, sizeof(state.error), "%s: %s", job->destination, SDL_GetError());
        failures++;
    } else {
        for (int i = 0; i < job->count && !stopped(); ++i) {
            const char *path = job->next ? job->next(job->ctx) : job->sources[i];
            if (!path || !*path) {
                SDL_strlcpy(state.error, "Could not read selection", sizeof(state.error));
                failures++;
                break;
            }
            SDL_snprintf(state.message, sizeof(state.message), "%s %s", verbs[job->op], filename(path));
            if (i == 0) publish();
            Meta before = {0};
            bool track = !remote(path) && !remote(job->destination) &&
                         (paste_job || job->op == OP_RENAME || job->op == OP_TRASH);
            bool captured = !track || inspect((Node){NULL, path}, &before);
            char *recycled = NULL;
            if (!run_item(job, &folder, path, &recycled)) {
                free(recycled);
                if (state.cancelled) break;
                size_t n = strlen(state.error);
                SDL_snprintf(state.error + n, sizeof(state.error) - n, "%s%s: %s", n ? "\n" : "",
                             filename(path), SDL_GetError());
                failures++;
            } else {
                if (!captured) batch->barrier = true;
                record_change(batch, path, job->destination, &before, recycled);
                if (!paste_job && job->op != OP_DELETE && job->op != OP_TRASH) state.files++;
            }
            state.completed++;
        }
        if (local_target) close_dir(&folder);
    }
    bool cleared = batch->barrier;
    if (cleared) clear_history();
    if (batch->barrier || !batch->items.length) free_batch(batch);
    else {
        g_queue_clear_full(&redo_jobs, free_batch);
        push_batch(&undo_jobs, batch);
    }
    if (job->release) job->release(job->ctx);
    free_job(job);
    state.busy = false;
    if (failures)
        SDL_snprintf(state.message, sizeof(state.message), "%d failed", failures);
    else if (cleared && !state.cancelled)
        SDL_strlcpy(state.message, "Done · File history cleared", sizeof(state.message));
    else if (!replay || state.cancelled)
        SDL_strlcpy(state.message, state.cancelled ? "Cancelled" : "Done", sizeof(state.message));
    publish();
    return 0;
}

static bool start(Operation op, const char **sources, int count, const char *destination, void *ctx,
                  const char *(*next)(void *), void (*release)(void *)) {
    if (jobs_progress().busy) return SDL_SetError("Another operation is running");
    if (op < OP_COPY || op > OP_REDO) return SDL_SetError("Invalid operation");
    bool standalone = op == OP_EMPTY_TRASH || op == OP_UNDO || op == OP_REDO;
    if (!standalone && op != OP_DELETE && op != OP_TRASH && (!destination || !*destination))
        return SDL_SetError("Missing destination");
    if (op == OP_MKDIR || op == OP_NEW_FILE) {
        sources = &destination;
        count = 1;
    }
    if (standalone ? (sources || next || count) :
        ((!sources && !next) || count < 1 || ((op == OP_RENAME || op == OP_DECOMPRESS) && count != 1)))
        return SDL_SetError("Invalid selection");

    // One packed immutable snapshot even for very large selections.
    size_t bytes = sizeof(char *) * (size_t)count;
    for (int i = 0; sources && i < count; ++i) {
        if (!sources[i] || !*sources[i]) return SDL_SetError("Missing path");
        size_t size = strlen(sources[i]) + 1;
        if (size > SIZE_MAX - bytes) return SDL_OutOfMemory();
        bytes += size;
    }
    Job *job = calloc(1, sizeof(*job));
    if (!job || (sources && !(job->sources = malloc(bytes))) ||
        (destination && !(job->destination = strdup(destination)))) {
        free_job(job);
        return SDL_OutOfMemory();
    }
    job->op = op;
    job->count = count;
    job->ctx = ctx;
    job->next = next;
    job->release = release;
    char *cursor = sources ? (char *)(job->sources + count) : NULL;
    for (int i = 0; sources && i < count; ++i) {
        job->sources[i] = cursor;
        size_t n = strlen(sources[i]) + 1;
        memcpy(cursor, sources[i], n);
        cursor += n;
    }
    join_worker();
    SDL_SetAtomicInt(&stop, 0);
    state = (Progress){.busy = true, .total = count};
    SDL_strlcpy(state.message, verbs[op], sizeof state.message);
    publish();
    worker = SDL_CreateThread(process, "file-job", job);
    if (worker) return true;
    free_job(job);
    state.busy = false;
    SDL_strlcpy(state.error, SDL_GetError(), sizeof(state.error));
    publish();
    return false;
}

bool jobs_start(Operation op, const char **sources, int count, const char *destination) {
    return start(op, sources, count, destination, NULL, NULL, NULL);
}

bool jobs_start_stream(Operation op, void *ctx, const char *(*next)(void *), void (*release)(void *),
                       int count, const char *destination) {
    if (!next || op == OP_MKDIR || op == OP_NEW_FILE) return SDL_SetError("Invalid streamed operation");
    return start(op, NULL, count, destination, ctx, next, release);
}
