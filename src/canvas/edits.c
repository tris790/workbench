#include "internal.h"

bool board_reserve(Canvas *c, int count) {
    if (count <= c->capacity)
        return true;
    int n = SDL_min(MAX_OBJECTS, SDL_max(count, SDL_max(32, c->capacity * 2)));
    Shape *items = SDL_realloc(c->items, n * sizeof(Shape));
    if (!items)
        return false;
    c->items = items;
    int *picks = SDL_realloc(c->picks, 2 * n * sizeof(int));
    if (!picks)
        return false;
    c->picks = picks;
    c->capacity = n;
    return true;
}

static void release_change(Change *ch) {
    for (int i = 0; i < ch->count; ++i)
        board_release(&ch->entries[i].alternate);
    SDL_free(ch->entries);
    *ch = (Change){0};
}

static void discard_oldest(Canvas *c, int count) {
    while (count < c->edits && c->history[count].joined)
        ++count;
    for (int i = 0; i < count; ++i)
        release_change(c->history + i);
    c->edits -= count;
    c->applied -= count;
    memmove(c->history, c->history + count, c->edits * sizeof(Change));
}

void board_clear_history(Canvas *c) {
    for (int i = 0; i < c->edits; ++i)
        release_change(c->history + i);
}

// A change owns one side of a whole edit. Move the intervening runs just
// once, even when a large selection is interleaved with unselected objects.
static void exchange(Canvas *c, Change *ch) {
    Uint64 revision = c->revision;
    c->revision = ch->revision;
    ch->revision = revision;
    c->redraw = true;
    if (ch->kind == SET_PAPER) {
        Uint32 paper = c->paper;
        c->bytes = c->bytes - (paper ? 4 : 0) + (ch->paper ? 4 : 0);
        c->paper = ch->paper;
        ch->paper = paper;
        c->restyle = true;
        return;
    }
    bool adding = ch->kind == INSERT_ITEMS, removing = ch->kind == REMOVE_ITEMS;
    int read = adding ? c->count : ch->entries[0].at;
    int write = adding ? read + ch->count : read;
    ch->cost = ch->count * sizeof(EditEntry);
    c->picked = 0;
    for (int n = 0; n < ch->count; ++n) {
        int i = adding ? ch->count - n - 1 : n;
        EditEntry *entry = ch->entries + i;
        int at = entry->at;
        Shape prev = adding ? (Shape){0} : c->items[at];
        Shape next = entry->alternate;
        if (adding) {
            int run = write - at - 1;
            read -= run;
            if (run)
                memmove(c->items + at + 1, c->items + read, run * sizeof(Shape));
            write = at;
        } else if (removing) {
            int run = at - read;
            if (run)
                memmove(c->items + write, c->items + read, run * sizeof(Shape));
            write += run;
            read = at + 1;
        }
        if (!adding) {
            c->bound -= connected(&prev);
            c->bytes -= record_bytes(&prev);
            c->pixels -= image_pixels(&prev);
            c->paths -= path_bytes(&prev);
            ch->cost += record_bytes(&prev) + 4 * image_pixels(&prev) + path_bytes(&prev);
        }
        if (!removing) {
            c->items[at] = next;
            c->bound += connected(&next);
            c->bytes += record_bytes(&next);
            c->pixels += image_pixels(&next);
            c->paths += path_bytes(&next);
            if (c->tool == SELECT)
                c->picks[i] = at;
        }
        entry->alternate = prev;
    }
    if (removing) {
        if (read < c->count)
            memmove(c->items + write, c->items + read, (c->count - read) * sizeof(Shape));
        c->count -= ch->count;
        ch->kind = INSERT_ITEMS;
    } else {
        if (adding) {
            c->count += ch->count;
            ch->kind = REMOVE_ITEMS;
        }
        if (c->tool == SELECT)
            c->picked = ch->count;
    }
    c->candidate = -1;
    c->snap = 0;
    board_resolve_links(c, false);
    board_refresh_selection(c);
}

void board_history(Canvas *c, bool undo) {
    if (undo && c->applied)
        do
            exchange(c, &c->history[--c->applied]);
        while (c->applied && c->history[c->applied].joined);
    else if (!undo && c->applied < c->edits)
        do
            exchange(c, &c->history[c->applied++]);
        while (c->applied < c->edits && c->history[c->applied].joined);
}

static bool fits(const Canvas *c, const Change *ch) {
    if (ch->kind == INSERT_ITEMS && ch->count > MAX_OBJECTS - c->count)
        return false;
    size_t bytes = c->bytes + (ch->kind == SET_PAPER ? 4 : 0), pixels = c->pixels, paths = c->paths;
    for (int i = 0; i < ch->count; ++i) {
        const EditEntry *entry = ch->entries + i;
        if (ch->kind != INSERT_ITEMS) {
            const Shape *old = c->items + entry->at;
            bytes -= record_bytes(old);
            pixels -= image_pixels(old);
            paths -= path_bytes(old);
        }
        if (ch->kind == REMOVE_ITEMS)
            continue;
        const Shape *s = &entry->alternate;
        if (!(s->weight > 0 && s->weight <= 1e15 && fabs(s->a.x) <= 1e15 && fabs(s->a.y) <= 1e15 &&
              fabs(s->b.x) <= 1e15 && fabs(s->b.y) <= 1e15) ||
            ((s->kind == PHOTO || s->kind == LABEL) && (s->a.x >= s->b.x || s->a.y >= s->b.y)) ||
            (label_container(s) && s->data && !(s->label_scale > 0 && s->label_scale <= 1e15)))
            return false;
        bytes += record_bytes(s);
        pixels += image_pixels(s);
        paths += path_bytes(s);
    }
    return bytes <= MAX_BYTES && pixels <= MAX_PIXELS && paths <= (128u << 20);
}

// Validate and allocate before touching the document or its redo stack.
static bool commit(Canvas *c, Change ch, bool select) {
    if (!fits(c, &ch)) {
        board_message(c, "Canvas size limit reached");
        release_change(&ch);
        return false;
    }
    if (ch.kind == INSERT_ITEMS && !board_reserve(c, c->count + ch.count)) {
        board_message(c, "Out of memory");
        release_change(&ch);
        return false;
    }
    while (c->edits > c->applied)
        release_change(&c->history[--c->edits]);
    if (c->edits == SDL_arraysize(c->history))
        discard_oldest(c, 1);
    if (select)
        c->tool = SELECT;
    if (ch.kind == INSERT_ITEMS)
        for (int i = 0; i < ch.count; ++i)
            ch.entries[i].alternate.id = ++c->next_id;
    ch.revision = ++c->serial;
    ch.joined = c->cut;
    exchange(c, &ch);
    c->history[c->edits++] = ch;
    c->applied = c->edits;
    // Conservatively charge shared images and paths. Keep at least the last undo.
    size_t budget = 128u << 20;
    int newest = c->edits - 1;
    while (newest && c->history[newest].joined)
        --newest;
    for (int i = c->edits - 1; i >= 0; --i) {
        size_t cost = c->history[i].cost;
        if (cost > budget && i < newest) {
            discard_oldest(c, i + 1);
            break;
        }
        budget -= SDL_min(budget, cost);
    }
    return true;
}

static EditEntry *allocate_entries(Canvas *c, int count) {
    EditEntry *entries = SDL_calloc(count, sizeof(EditEntry));
    if (!entries)
        board_message(c, "Out of memory");
    return entries;
}

// Take ownership of a completed draft, including on failure.
void board_edit(Canvas *c, int at, Shape s) {
    EditEntry *entries = allocate_entries(c, 1);
    if (!entries) {
        board_release(&s);
        return;
    }
    if (at >= 0 && s.kind)
        s.id = c->items[at].id;
    entries[0] = (EditEntry){at < 0 ? c->count : at, s};
    Change ch = {.kind = at < 0   ? INSERT_ITEMS
                         : s.kind ? REPLACE_ITEMS
                                  : REMOVE_ITEMS,
                 .entries = entries,
                 .count = 1};
    commit(c, ch, false);
}

// Replace images with what is left of them and insert each piece above its
// source. Takes ownership of both lists, including on failure.
bool board_split(Canvas *c, EditEntry *rest, EditEntry *pieces, int count) {
    Change added = {.kind = INSERT_ITEMS, .entries = pieces, .count = count};
    if (!commit(c, (Change){.kind = REPLACE_ITEMS, .entries = rest, .count = count}, false)) {
        release_change(&added);
        return false;
    }
    c->cut = true;
    if (commit(c, added, false))
        return true;
    board_revert_cut(c);
    return false;
}

void board_revert_cut(Canvas *c) {
    c->cut = false;
    c->tool = CUT;
    board_history(c, true);
    while (c->edits > c->applied)
        release_change(&c->history[--c->edits]);
}

void board_set_paper(Canvas *c, Uint32 paper) {
    board_style.paper = paper;
    if (paper != c->paper)
        commit(c, (Change){.kind = SET_PAPER, .paper = paper}, false);
}

bool board_insert(Canvas *c, const Shape *items, int count) {
    if (count < 1)
        return false;
    EditEntry *entries = allocate_entries(c, count);
    if (!entries)
        return false;
    for (int i = 0; i < count; ++i) {
        entries[i] = (EditEntry){c->count + i, items[i]};
        Shape *s = &entries[i].alternate;
        s->from = board_local_link(items, NULL, count, s->from, c->next_id);
        s->to = board_local_link(items, NULL, count, s->to, c->next_id);
        if (items[i].data)
            ++items[i].data->refs;
    }
    return commit(c, (Change){.kind = INSERT_ITEMS, .entries = entries, .count = count}, true);
}

void board_edit_picked(Canvas *c, int op) {
    if (!c->picked)
        return;
    EditEntry *entries = allocate_entries(c, c->picked);
    if (!entries)
        return;
    bool changed = false;
    for (int i = 0; i < c->picked; ++i) {
        int at = c->picks[i];
        Shape s = c->items[at];
        if (op == REMOVE_PICKED)
            s = (Shape){0};
        else if (op == DUPLICATE_PICKED) {
            translate_shape(&s, 18 / c->zoom, 18 / c->zoom);
            s.from = board_local_link(c->items, c->picks, c->picked, s.from, c->next_id);
            s.to = board_local_link(c->items, c->picks, c->picked, s.to, c->next_id);
            at = c->count + i;
        } else if (op == TRANSFORM_PICKED)
            s = board_transformed(c, at);
        else if (op == TEXT_INK)
            set_text_color(&s, c->mix);
        else if (op == OPACITY)
            s.clear = c->clear;
        else if (s.kind != PHOTO) {
            if (op == FILL && (s.kind == BOX || s.kind == OVAL))
                s.filled = c->filled;
            else if (op == WEIGHT && s.kind != LABEL)
                s.weight = board_widths[c->weight] / c->zoom;
            else if (op == INK)
                s.color = c->mix;
        }
        const Shape *old = c->items + c->picks[i];
        changed |= old->weight != s.weight || old->color != s.color || old->filled != s.filled ||
                   old->label_swatch != s.label_swatch || old->label_ink != s.label_ink || old->clear != s.clear;
        entries[i] = (EditEntry){at, s};
        if (s.data)
            ++s.data->refs;
    }
    Change ch = {.kind = op == REMOVE_PICKED      ? REMOVE_ITEMS
                         : op == DUPLICATE_PICKED ? INSERT_ITEMS
                                                  : REPLACE_ITEMS,
                 .entries = entries,
                 .count = c->picked};
    if (changed || op == TRANSFORM_PICKED || op == DUPLICATE_PICKED || op == REMOVE_PICKED)
        commit(c, ch, false);
    else
        release_change(&ch);
}
