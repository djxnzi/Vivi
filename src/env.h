struct ArenaBlock;
struct ArenaMark {
    ArenaBlock *head;
    size_t used;
};

struct Scope {
    ArenaMark mark;
    int pending_base;
    long start;
};

struct Pending {
    void *p;
    size_t size;
    long born;
};

struct LoopVar {
    const char *name;
    int len;
};
struct LoopFrame {
    LoopVar vars[2];
    int var_count;
};

static Env* env_new(Env *parent);
static void env_init_stack(Env *env, EnvEntry *inline_entries, int inline_cap, Env *parent);
static Env* env_promote_stack(Env *src);
static void env_grow_entries(Env *env);
static EnvEntry* env_find_local(Env *env, const char *name, int len);
static EnvEntry* env_find(Env *env, const char *name, int len);
static Value value_copy(Value v, bool own = true);
static void pending_push(void *p, size_t size, long born);
static void value_drop(Value v);
static bool closes_over(Value v, Env *env);
static void entry_drop(Env *env, EnvEntry *e);
static void env_release(Env *env);
static void env_drop(Env *env);
static Scope scope_open();
static void scope_reset(Scope *s);
static bool env_define(Env *env, const char *name, int len, Value value, bool is_const, bool proctime_owned = false, bool is_local = false, void *static_box = nullptr);
static void env_set_type_annotation(Env *env, const char *name, int len, AstNode *type_annotation);
static bool env_get(Env *env, const char *name, int len, Value *out);
static bool env_assign(Env *env, const char *name, int len, Value value);
static Env* build_closure_env();
static void print_traceback(int err_line, int err_col, FILE *dest);
static void loop_stack_push(LoopFrame frame);

static Env *global_env = nullptr;
static Env *root_env = nullptr;
static Env *scope_env = nullptr;

static const size_t release = (size_t)-1;

static LoopFrame *loop_stack = nullptr;
static int loop_stack_count = 0, loop_stack_capacity = 0;

static Pending *pending = nullptr;
static int pending_count = 0, pending_capacity = 0;
static long epoch = 1;