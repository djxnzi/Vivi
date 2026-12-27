static Value return_value;
static AstNode *return_type_expected = nullptr;
static int current_line = 0, current_col = 0;
static Value* resolve_place(AstNode *node, bool create = false, bool *fresh = nullptr, bool missing_key_null = false);
static Value* struct_field_slot(Value obj, const char *name, int len);
static bool array_locate(ObjArray *a, Value idx, int *pos);
static void assign_apply(Value *slot, TokenType op, Value rhs, bool fresh);
static bool same_place(AstNode *a, AstNode *b);
static bool try_str_append(Value *slot, AstNode *target, TokenType op, AstNode *value);
static Value assign_op_eval(TokenType op, Value old, Value rhs);
static Value auto_deref(AstNode *obj_node, Value obj);
static Value eval_expr(AstNode *node);
static Value eval_block_as_expr(AstNode *block);
static Value* selector_search(AstNode *expr);
static bool is_flagged(AstNode *param);
static Value eval_expected(AstNode *expr, AstNode *type, Env *fallback_env = nullptr);
static Value call_function(ObjFn *fn, Value *arg_values, int arg_count, Value *self = nullptr, int call_line = 0, int call_col = 0, Value *out_self = nullptr, AstNode *call_node = nullptr);
static Value call_method(ObjFn *fn, AstNode *receiver_expr, Value obj, Value *arg_values, int arg_count, int line, int col, AstNode *call_node = nullptr);

struct FnShape { AstNode **params; int param_count; const char *name; int len; AstNode *return_type; AstNode *body; };
static FnShape get_fn_shape(AstNode *decl) ;

static bool forwarded_args(AstNode *arg, ObjArray **out);