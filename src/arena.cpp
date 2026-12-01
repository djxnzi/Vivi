#define ARENA_BLOCK_SIZE (64 * 1024)
#define ARENA_MAX_ALLOC  (256 * 1024 * 1024)

struct ArenaBlock {
    ArenaBlock *next;
    size_t used;
    size_t cap;
    unsigned char *data;
};

struct Arena {
    ArenaBlock *head;
};

// this change required so threads dont cause issues.

static thread_local Arena g_ast_arena = { nullptr };    // AST and source, never release this
static thread_local Arena g_temp_arena = { nullptr };   // runtime temps, released back to a marked point
static thread_local Arena g_value_arena = { nullptr };  // copies owned, recycled through g_free
static thread_local ArenaBlock *g_spare = nullptr;      // released temp blocks, reused before malloc
static thread_local void *g_free[64];                   // free value chunks, indexed by log2 of chunk size

static void alloc_guard_fail(size_t size) {
    try_depth = 0;
    top_exit_code = CODE_PANIC;
    error_handler = &top_handler;
    print_err("alloc_guard", size, (size_t)ARENA_MAX_ALLOC);
    exit(CODE_PANIC);
}

static void oom_fail(size_t size) {
    fprintf(stderr, "Out of memory allocating %zu bytes.\n", size);
    exit(CODE_PANIC);
}

static ArenaBlock* arena_new_block(size_t cap = ARENA_BLOCK_SIZE) {
    ArenaBlock *b = nullptr;

    if (cap <= ARENA_BLOCK_SIZE && g_spare) {
        b = g_spare;
        g_spare = b->next;
    } else {
        size_t alloc_cap = cap > ARENA_BLOCK_SIZE ? cap : (size_t)ARENA_BLOCK_SIZE;
        b = (ArenaBlock*)malloc(sizeof(ArenaBlock) + alloc_cap);
        if (!b) oom_fail(alloc_cap);
        b->cap = alloc_cap;
        b->data = (unsigned char*)(b + 1);
    }

    b->next = nullptr;
    b->used = 0;
    return b;
}

static void* arena_alloc(size_t size, Arena *arena = &g_temp_arena) {
    if (size > ARENA_MAX_ALLOC) {
        alloc_guard_fail(size);
    }

    size = (size + 7) & ~((size_t)7);

    if (!arena->head || arena->head->used + size > arena->head->cap) {
        ArenaBlock *nb = arena_new_block(size);
        nb->next = arena->head;
        arena->head = nb;
    }

    ArenaBlock *b = arena->head;
    void *ptr = b->data + b->used;
    b->used += size;
    return ptr;
}

static ArenaMark temp_mark() {
    ArenaBlock *b = g_temp_arena.head;
    return { b, b ? b->used : 0 };
}

static void temp_release(ArenaMark m) {
    while (g_temp_arena.head != m.head) {
        ArenaBlock *b = g_temp_arena.head;
        g_temp_arena.head = b->next;
        if (b->cap > ARENA_BLOCK_SIZE) {
            free(b);
        } else {
            b->next = g_spare;
            g_spare = b;
        }
    }
    if (m.head) m.head->used = m.used;
}

static int size_class(size_t size) {
    int c = 4;
    while (((size_t)1 << c) < size) c++;
    return c;
}

static void* value_alloc(size_t size) {
    if (size > ARENA_BLOCK_SIZE) {
        if (size > ARENA_MAX_ALLOC) {
            alloc_guard_fail(size);
        }
        void *p = malloc(size);
        if (!p) oom_fail(size);
        return p;
    }

    int c = size_class(size);
    void *p = g_free[c];
    if (p) { g_free[c] = *(void**)p; return p; }
    return arena_alloc((size_t)1 << c, &g_value_arena);
}

static void value_release(void *p, size_t size) {
    if (size > ARENA_BLOCK_SIZE) {
        free(p);
        return;
    }

    int c = size_class(size);
    *(void**)p = g_free[c];
    g_free[c] = p;
}

void ast_arena_free_all() {
    ArenaBlock *b = g_ast_arena.head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    g_ast_arena.head = nullptr;
}