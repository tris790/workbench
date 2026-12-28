// Owned by the single file worker. Each batch records successful top-level
// entries only, independent of the selection, clipboard and current directory.
typedef struct {
    char *source, *target, *recycled;
    Meta before, after;
} FileChange;

typedef struct {
    Operation op;
    GQueue items;
    size_t bytes;
    bool barrier;
} FileBatch;

static GQueue undo_jobs, redo_jobs;
enum { HISTORY_BYTES = 16 << 20, HISTORY_BATCHES = 64 };

static void free_change(void *ptr) {
    FileChange *change = ptr;
    g_free(change->source);
    g_free(change->target);
    free(change->recycled);
    g_free(change);
}

static void free_batch(void *ptr) {
    FileBatch *batch = ptr;
    g_queue_clear_full(&batch->items, free_change);
    g_free(batch);
}

static void clear_history(void) {
    g_queue_clear_full(&undo_jobs, free_batch);
    g_queue_clear_full(&redo_jobs, free_batch);
}

static size_t change_bytes(const FileChange *change) {
    return sizeof *change + sizeof(GList) + strlen(change->source) + strlen(change->target) +
           (change->recycled ? strlen(change->recycled) : 0) + 3;
}

static void append_change(FileBatch *batch, FileChange *change) {
    batch->bytes += change_bytes(change);
    g_queue_push_tail(&batch->items, change);
    if (batch->bytes > HISTORY_BYTES) batch->barrier = true;
}

static void push_batch(GQueue *stack, FileBatch *batch) {
    if (!batch->items.length) {
        free_batch(batch);
        return;
    }
    g_queue_push_tail(stack, batch);
    size_t bytes = 0;
    for (GList *p = stack->head; p; p = p->next) bytes += ((FileBatch *)p->data)->bytes;
    while (stack->length > HISTORY_BATCHES || bytes > HISTORY_BYTES) {
        FileBatch *oldest = g_queue_pop_head(stack);
        bytes -= oldest->bytes;
        free_batch(oldest);
    }
}

static bool matches(const Meta *expected, const Meta *actual) {
    if (expected->kind != actual->kind || !same(&expected->info, &actual->info)) return false;
    // Undoing child operations changes the directory timestamp. Creation
    // uses rmdir and copied trees are checked separately before recycling.
    if (expected->kind == DIRECTORY) return true;
#ifdef _WIN32
    return expected->info.nFileSizeHigh == actual->info.nFileSizeHigh &&
           expected->info.nFileSizeLow == actual->info.nFileSizeLow &&
           !CompareFileTime(&expected->info.ftCreationTime, &actual->info.ftCreationTime) &&
           !CompareFileTime(&expected->info.ftLastWriteTime, &actual->info.ftLastWriteTime);
#else
#ifdef __APPLE__
    struct timespec a = expected->info.st_mtimespec, b = actual->info.st_mtimespec;
#else
    struct timespec a = expected->info.st_mtim, b = actual->info.st_mtim;
#endif
    return expected->info.st_size == actual->info.st_size && a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
#endif
}

static bool check_change(const char *path, const Meta *expected, Meta *now) {
    if (!inspect((Node){NULL, path}, now)) return false;
    return matches(expected, now) || SDL_SetError("Item changed since the operation");
}

static bool empty_file(const Meta *meta) {
#ifdef _WIN32
    return meta->kind == REGULAR && !meta->info.nFileSizeHigh && !meta->info.nFileSizeLow;
#else
    return meta->kind == REGULAR && !meta->info.st_size;
#endif
}

static void record_change(FileBatch *batch, const char *path, const char *destination, Meta *before,
                          char *recycled) {
    Operation op = batch->op;
#ifdef _WIN32
    // The Recycle Bin adapter cannot return a restorable archive output.
    if (op == OP_COMPRESS || op == OP_DECOMPRESS) batch->barrier = true;
#endif
    if (op == OP_DELETE || (op == OP_TRASH && !recycled) || remote(path) || remote(destination))
        batch->barrier = true;
    if (batch->barrier) {
        free(recycled);
        return;
    }
    FileChange *change = g_new0(FileChange, 1);
    change->source = g_strdup(path);
    change->target = op == OP_COPY || op == OP_MOVE ? g_build_filename(destination, filename(path), NULL)
                     : op == OP_TRASH              ? g_strdup(recycled)
                                                   : g_strdup(destination);
    free(recycled);
    change->before = *before;
    if (!inspect((Node){NULL, change->target}, &change->after) ||
        ((op == OP_TRASH || op == OP_RENAME) && !same(&before->info, &change->after.info)) ||
        (op == OP_MKDIR && change->after.kind != DIRECTORY) ||
        (op == OP_NEW_FILE && !empty_file(&change->after))) {
        free_change(change);
        batch->barrier = true;
        return;
    }
    append_change(batch, change);
}

static bool restore_item(const char *path, const char *dest) {
    if (rename_exclusive((Node){NULL, path}, (Node){NULL, dest}) != MOVED) return false;
#ifdef __linux__
    // Remove the freedesktop record only after exclusive restoration succeeds.
    g_autofree char *files = g_path_get_dirname(path);
    g_autofree char *root = g_path_get_dirname(files);
    g_autofree char *record = g_strconcat(filename(path), ".trashinfo", NULL);
    Directory trash = {0}, info = {0};
    if (g_str_has_suffix(files, "/files") && open_dir((Node){NULL, root}, &trash, false)) {
        if (open_dir((Node){&trash, "info"}, &info, false)) {
            unlinkat(dirfd(info.stream), record, 0);
            close_dir(&info);
        }
        close_dir(&trash);
    }
#endif
    return true;
}

static bool repeat_transfer(const char *source, const char *dest, bool move) {
    g_autofree char *parent = g_path_get_dirname(dest);
    Directory folder;
    if (!open_dir((Node){NULL, parent}, &folder, true)) return false;
    bool ok = paste((Node){NULL, source}, &folder, move);
    close_dir(&folder);
    return ok;
}

// A recreated file or cross-volume move has a new identity. Carry it into
// adjacent actions on the same object, e.g. redo create followed by redo rename.
static void rebind_changes(GQueue *stack, GHashTable *changes, bool redo) {
    if (!g_hash_table_size(changes)) return;
    for (GList *p = stack->tail; p; p = p->prev) {
        FileBatch *batch = p->data;
        for (GList *i = batch->items.head; i; i = i->next) {
            FileChange *item = i->data;
            Meta *stamp = redo ? &item->before : &item->after;
            Meta *replacement = g_hash_table_lookup(changes, redo ? item->source : item->target);
            if (replacement && matches(stamp, replacement)) *stamp = replacement[1];
        }
    }
}

static bool replay_item(Operation op, FileChange *item, bool redo, GHashTable *changes) {
    const char *from = redo ? item->source : item->target;
    const char *to = redo ? item->target : item->source;
    Meta *expected = redo ? &item->before : &item->after;
    Meta *result = redo ? &item->after : &item->before;
    Meta now;
    bool creation = op == OP_NEW_FILE || op == OP_MKDIR;
    if (redo && creation) {
        Node dest = {NULL, to};
        if (!(op == OP_MKDIR ? make_dir(dest, false) : make_file(dest))) return false;
    } else if (redo && item->recycled) {
        if (!check_change(item->recycled, result, &now) || !restore_item(item->recycled, to)) return false;
        free(item->recycled);
        item->recycled = NULL;
    } else {
        if (!check_change(from, expected, &now)) return false;
        if (creation) {
            // Never recursively erase a created directory.
            if (op == OP_NEW_FILE && !empty_file(&now)) return SDL_SetError("File is no longer empty");
            if (!erase_node((Node){NULL, from}, &now, false)) return false;
            state.files++;
            return true;
        }
        if (op == OP_RENAME) {
            if (rename_exclusive((Node){NULL, from}, (Node){NULL, to}) != MOVED) return false;
        } else if (op == OP_MOVE || (redo && op == OP_COPY)) {
            if (!repeat_transfer(from, to, op == OP_MOVE)) return false;
        } else if (op == OP_TRASH && !redo) {
            if (!restore_item(from, to)) return false;
        } else {
            if (redo && op != OP_TRASH) return SDL_SetError("Cannot locate archive output in Trash");
            if (op == OP_COPY && now.kind == DIRECTORY) {
                if (!visit((Node){NULL, from}, (Node){NULL, to}, VERIFY_ONLY, 0) || stopped() ||
                    !check_change(from, expected, &now)) return false;
            }
            // Undoing a copy must never fall back to permanent deletion.
            char *recycled = NULL;
            TrashResult status = native_trash(from, &recycled);
            if (status == TRASH_UNSUPPORTED) return SDL_SetError("Trash unavailable for this item");
            if (status != TRASH_DONE) return false;
            if (op == OP_TRASH) {
                if (!recycled) return SDL_SetError("Cannot locate item in Trash");
                g_free(item->target);
                item->target = g_strdup(recycled);
                free(recycled);
                to = item->target;
            } else {
                item->recycled = recycled;
                state.files++;
                return true;
            }
        }
    }
    if (!inspect((Node){NULL, to}, &now)) return false;
    if (!matches(result, &now)) {
        Meta *pair = g_new(Meta, 2);
        pair[0] = *result;
        pair[1] = now;
        g_hash_table_insert(changes, g_strdup(to), pair);
    }
    *result = now;
    if (state.total == 1 && !(op == OP_TRASH && redo)) state.restored = SDL_strdup(to);
    if (op != OP_MOVE && op != OP_COPY) state.files++;
    return true;
}

static bool replay_batch(bool redo) {
    GQueue *stack = redo ? &redo_jobs : &undo_jobs;
    FileBatch *batch = g_queue_peek_tail(stack);
    if (!batch) {
        SDL_strlcpy(state.message, redo ? "Nothing to redo" : "Nothing to undo", sizeof state.message);
        return true;
    }
    FileBatch *done = g_new0(FileBatch, 1);
    done->op = batch->op;
    static const char *const actions[] = {
        [OP_COPY] = "copy", [OP_MOVE] = "move", [OP_TRASH] = "move to Trash", [OP_RENAME] = "rename",
        [OP_MKDIR] = "new folder", [OP_NEW_FILE] = "new file", [OP_COMPRESS] = "compression",
        [OP_DECOMPRESS] = "extraction",
    };
    const char *action = actions[batch->op];
    g_autoptr(GHashTable) changes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    state.total = batch->items.length;
    bool ok = true;
    while (batch->items.length && !stopped()) {
        FileChange *item = g_queue_peek_tail(&batch->items);
        const char *name = filename(batch->op == OP_TRASH ? item->source : item->target);
        SDL_snprintf(state.message, sizeof state.message, "%s %s", redo ? "Redoing" : "Undoing", name);
        size_t bytes = change_bytes(item);
        if (!replay_item(batch->op, item, redo, changes)) {
            if (!state.cancelled)
                SDL_snprintf(state.error, sizeof state.error, "%s: %s", name, SDL_GetError());
            ok = false;
            break;
        }
        batch->bytes -= bytes;
        append_change(done, g_queue_pop_tail(&batch->items));
        state.completed++;
    }
    if (!batch->items.length) free_batch(g_queue_pop_tail(stack));
    rebind_changes(stack, changes, redo);
    if (ok && !state.cancelled) {
        const char *verb = redo ? "Redid" : "Undid";
        if (state.completed == 1) {
            FileChange *item = g_queue_peek_tail(&done->items);
            const char *path = done->op == OP_TRASH ? item->source : item->target;
            SDL_snprintf(state.message, sizeof state.message, "%s %s · %s", verb, action, filename(path));
        } else {
            SDL_snprintf(state.message, sizeof state.message, "%s %s · %d items", verb, action, state.completed);
        }
    }
    push_batch(redo ? &undo_jobs : &redo_jobs, done);
    return ok;
}
