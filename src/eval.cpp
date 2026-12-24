static Value* struct_field_slot(Value obj, const char *name, int len) {
    if (obj.type != ValueType::Struct) return nullptr;
    ObjStruct *s = (ObjStruct*)obj.as.obj;
    if (s->ns_env) {
        EnvEntry *e = env_find_local(s->ns_env, name, len);
        if (!e) return nullptr;
        return e->static_box ? &((ObjVar*)e->static_box)->value : &e->value;
    }
    for (int i = 0; i < s->count; i++) {
        if (s->fields[i].len == len && strncmp(s->fields[i].name, name, len) == 0) return &s->fields[i].value;
    }
    return nullptr;
}

static bool array_locate(ObjArray *a, Value idx, int *pos) {
    *pos = -1;
    if (idx.type == ValueType::Int) {
        *pos = array_find_index(a, idx.as.i);
    } else if (idx.type == ValueType::Str || idx.type == ValueType::Rune) {
        for (int i = 0; i < a->count && *pos < 0; i++) {
            if (values_equal(a->keys[i], idx)) *pos = i;
        }
    } else {
        print_err("int_or_str");
        return false;
    }
    return true;
}

static Value* resolve_place(AstNode *node, bool create, bool *fresh, bool missing_key_null) {
    if (fresh) *fresh = false;

    switch (node->type) {
        case IDENT: {
            EnvEntry *e = env_find(global_env, node->name, node->len);
            if (!e) { print_err("undefined", node->len, node->name); return nullptr; }
            return &e->value;
        }

        case FIELD_ACCESS: {
            if (!node->object) return selector_search(node);
            Value obj = auto_deref(node->object, eval_expr(node->object));
            if (obj.type != ValueType::Struct) { print_err("field_assignment"); return nullptr; }
            EnvEntry *ns_entry = ((ObjStruct*)obj.as.obj)->ns_env ? env_find_local(((ObjStruct*)obj.as.obj)->ns_env, node->field, node->len) : nullptr;
            if (ns_entry && ns_entry->is_const) { print_err("immut_redecl", node->len, node->field); return nullptr; }
            Value *slot = struct_field_slot(obj, node->field, node->len);
            if (!slot) print_err("no_field", node->len, node->field);
            return slot;
        }

        case INDEX: {
            Value cur = eval_expr(node->object);
            Value *slot = nullptr;
            for (int d = 0; d < node->index_count; d++) {
                if (cur.type != ValueType::Array) { print_err("arr_index"); return nullptr; }
                ObjArray *a = (ObjArray*)cur.as.obj;
                Value idx = eval_expr(node->indices[d]);
                int pos;
                if (!array_locate(a, idx, &pos)) return nullptr;
                if (pos < 0 && create && d == node->index_count - 1) {
                    array_needs_capacity(a, a->count + 1);
                    a->keys[a->count] = value_copy(idx, a->obj.refcount);
                    a->keyed++;
                    a->items[a->count] = make_null();
                    pos = a->count++;
                    if (fresh) *fresh = true;
                }
                if (pos < 0) {
                    if (missing_key_null && (idx.type == ValueType::Str || idx.type == ValueType::Rune)) return nullptr;
                    print_err("index_not_found");
                    return nullptr;
                }
                slot = &a->items[pos];
                cur = *slot;
            }
            return slot;
        }

        default:
            print_err("unary");
            return nullptr;
    }
}

static Value assign_op_eval(TokenType op, Value old, Value rhs) {
    switch (op) {
        case TOK_PLUSEQ:  return eval_math(TOK_PLUS, old, rhs);
        case TOK_MINUSEQ: return eval_math(TOK_MINUS, old, rhs);
        case TOK_STAREQ:  return eval_math(TOK_STAR, old, rhs);
        case TOK_MODEQ:   return eval_math(TOK_PERCENT, old, rhs);
        case TOK_TILDEEQ: return eval_concat(old, rhs);
        default:          return eval_math(TOK_SLASH, old, rhs);
    }
}

static void assign_apply(Value *slot, TokenType op, Value rhs, bool fresh) {
    if (op == TOK_TILDEEQ && !fresh && str_append_inplace(slot, rhs)) return;
    if (op != TOK_ASSIGN && !fresh) rhs = assign_op_eval(op, *slot, rhs);
    value_drop(*slot);
    *slot = value_copy(rhs);
}

static Value auto_deref(AstNode *obj_node, Value obj) {
    if (obj_node->type != IDENT || obj.type != ValueType::Int) return obj;
    EnvEntry *e = env_find(global_env, obj_node->name, obj_node->len);
    if (!e || !e->type_annotation) return obj;
    if (e->type_annotation->type != UNARY || e->type_annotation->op != TOK_STAR) return obj;
    return *(Value*)obj.as.i;
}

static Value eval_expr(AstNode *node) {
    current_line = node->line;
    current_col = node->col;

    switch (node->type) {
        case INT_LIT:   return make_int(node->int_val);
        case FLOAT_LIT: return make_float(node->float_val);
        case BOOL_LIT:  return make_bool(node->bool_val);
        case NULL_LIT:  return make_null();
        case STR_LIT:   return make_str(node->text, node->len);
        case RUNE_LIT:  return make_rune(node->text, node->len);
        
        case CALL: {
            
            if (node->callee->type == IDENT) {
                Value maybe_builtin;
                if (env_get(global_env, node->callee->name, node->callee->len, &maybe_builtin) &&
                    maybe_builtin.type == ValueType::Fn && ((ObjFn*)maybe_builtin.as.obj)->is_native) {
                    Value *arg_values = nullptr;
                    if (node->arg_count > 0) {
                        arg_values = (Value*)arena_alloc(sizeof(Value) * node->arg_count);

                        ObjFn *bfn = (ObjFn*)maybe_builtin.as.obj;
                        for (int i = 0; i < node->arg_count; i++) {
                            arg_values[i] = eval_expr(node->args[i]);
                            if (bfn->native == builtin_peek && node->args[i]->type == IDENT) {
                                EnvEntry *e = env_find(global_env, node->args[i]->name, node->args[i]->len);
                                AstNode *ann = e ? e->type_annotation : nullptr;
                                if (ann && ann->type == UNARY && ann->op == TOK_STAR && ann->operand) {
                                    int row = type_index(ann->operand->name, ann->operand->len);
                                    if (row >= 0) arg_values[i].ty = (unsigned char)(row + 1);
                                }
                            }
                        }
                    }
                    return call_function((ObjFn*)maybe_builtin.as.obj, arg_values, node->arg_count, nullptr, node->line, node->col);
                }
            }

            if (node->callee->type == IDENT) {
                AstNode *struct_decl = find_struct_decl(node->callee->name, node->callee->len);
                if (struct_decl) {
                    ObjStruct *s = (ObjStruct*)arena_alloc(sizeof(ObjStruct));
                    s->obj.type = ValueType::Struct;
                    s->obj.refcount = 0;
                    s->type_name = struct_decl->name;
                    s->type_name_len = struct_decl->len;
                    s->ns_env = nullptr;
                    int field_count = struct_decl->field_count;
                    s->fields = field_count ? (StructField*)arena_alloc(sizeof(StructField) * field_count) : nullptr;
                    s->count = s->capacity = field_count;
                    for (int i = 0; i < field_count; i++) {
                        AstNode *f = struct_decl->fields[i];
                        s->fields[i].name = f->name;
                        s->fields[i].len = f->len;
                        if (i < node->arg_count) {
                            s->fields[i].value = eval_expr(node->args[i]);
                        } else {
                            s->fields[i].value = f->value ? eval_expr(f->value) : make_null();
                        }
                    }
                    Value v; v.type = ValueType::Struct; v.as.obj = (Obj*)s;
                    return v;
                }
            }

            if (node->callee->type == FIELD_ACCESS) {
                AstNode *fa = node->callee;

                Value ns;
                if (fa->object->type == FIELD_ACCESS && fa->object->object
                    && env_get(global_env, fa->object->field, fa->object->len, &ns)) {
                    ObjFn *ns_fn = find_method(fa->field, fa->len, &ns);
                    if (ns_fn) {
                        AstNode *recv = fa->object->object;
                        Value self = auto_deref(recv, eval_expr(recv));
                        Value *arg_values = nullptr;
                        if (node->arg_count > 0) {
                            arg_values = (Value*)arena_alloc(sizeof(Value) * node->arg_count);
                            for (int i = 0; i < node->arg_count; i++) arg_values[i] = eval_expr(node->args[i]);
                        }
                        return call_method(ns_fn, recv, self, arg_values, node->arg_count, node->line, node->col, node);
                    }
                }

                Value obj = eval_expr(fa->object);

                if (obj.type == ValueType::Frame) {
                    EnvEntry *entry = env_find_local(((ObjFrame*)obj.as.obj)->frame, fa->field, fa->len);
                    if (!entry || entry->value.type != ValueType::Fn || entry->is_const) {
                        print_err("no_field", fa->len, fa->field);
                        return make_null();
                    }
                    ObjFn *fn = (ObjFn*)entry->value.as.obj;
                    Value *arg_values = nullptr;
                    if (node->arg_count > 0) {
                        arg_values = (Value*)arena_alloc(sizeof(Value) * node->arg_count);
                        for (int j = 0; j < node->arg_count; j++) arg_values[j] = eval_expr(node->args[j]);
                    }
                    return call_function(fn, arg_values, node->arg_count, nullptr, node->line, node->col, nullptr, node);
                }

                Value *field = struct_field_slot(obj, fa->field, fa->len);
                if (field) {
                    if (field->type == ValueType::Struct && !((ObjStruct*)field->as.obj)->ns_env) {
                        Value made = value_copy(*field, false);
                        ObjStruct *s = (ObjStruct*)made.as.obj;
                        s->type_name = fa->field;
                        s->type_name_len = fa->len;
                        int arg = 0;
                        for (int i = 0; i < s->count && arg < node->arg_count; i++) {
                            if (s->fields[i].value.type == ValueType::Fn) continue;
                            s->fields[i].value = eval_expr(node->args[arg++]);
                        }
                        return made;
                    }
                    if (field->type != ValueType::Fn) {
                        print_err("not_function", fa->len, fa->field);
                        return make_null();
                    }
                    ObjFn *fn = (ObjFn*)field->as.obj;
                    FnShape shape = get_fn_shape(fn->decl);
                    int vi = (shape.param_count > 0 && shape.params[shape.param_count - 1]->is_variadic)
                           ? shape.param_count - 1 : -1;
                    Value *arg_values = nullptr;
                    if (node->arg_count > 0) {
                        arg_values = (Value*)arena_alloc(sizeof(Value) * node->arg_count);
                        for (int j = 0; j < node->arg_count; j++) {
                            AstNode *ptype = (vi >= 0 && j >= vi) ? shape.params[vi]->type_expr
                                           : (j < shape.param_count) ? shape.params[j]->type_expr : nullptr;
                            arg_values[j] = eval_expected(node->args[j], ptype, fn->closure);
                        }
                    }
                    return call_function(fn, arg_values, node->arg_count, &obj, node->line, node->col, nullptr, node);
                }

                ObjFn *method_fn = find_method(fa->field, fa->len);
                if (method_fn) {
                    Value *arg_values = nullptr;
                    if (node->arg_count > 0) {
                        arg_values = (Value*)arena_alloc(sizeof(Value) * node->arg_count);
                        for (int i = 0; i < node->arg_count; i++) arg_values[i] = eval_expr(node->args[i]);
                    }
                    return call_method(method_fn, fa->object, obj, arg_values, node->arg_count, node->line, node->col, node);
                }
                if (obj.type == ValueType::Struct) {
                    print_err("not_method", fa->len, fa->field);
                    return make_null();
                }
                //return call_method_native(fa->field, fa->len, obj, arg_values, node->arg_count);
            }

            Value callee = eval_expr(node->callee);
            if (callee.type == ValueType::Str && node->arg_count == 1) {
                ObjStr *s = (ObjStr*)callee.as.obj;
                Value arg = eval_expr(node->args[0]);
                return eval_typecast(s->chars, s->len, arg);
            }
            if (callee.type == ValueType::Struct && !((ObjStruct*)callee.as.obj)->ns_env) {
                Value made = value_copy(callee, false);
                ObjStruct *s = (ObjStruct*)made.as.obj;
                if (node->callee->type == IDENT) {
                    s->type_name = node->callee->name;
                    s->type_name_len = node->callee->len;
                }
                int arg = 0;
                for (int i = 0; i < s->count && arg < node->arg_count; i++) {
                    if (s->fields[i].value.type == ValueType::Fn) continue;
                    s->fields[i].value = eval_expr(node->args[arg++]);
                }
                return made;
            }
            if (callee.type != ValueType::Fn) {
                print_err("not_callable");
                return make_null();
            }
            ObjFn *fn = (ObjFn*)callee.as.obj;

            FnShape shape = get_fn_shape(fn->decl);

            int vi = -1;
            for (int i = 0; i < shape.param_count; i++) {
                if (shape.params[i]->is_variadic) { vi = i; break; }
            }

            int total = node->arg_count;
            ObjArray *fwd;
            for (int i = vi; vi >= 0 && i < node->arg_count; i++) {
                if (forwarded_args(node->args[i], &fwd)) total += fwd->count - 1;
            }

            Value *arg_values = total > 0 ? (Value*)arena_alloc(sizeof(Value) * total) : nullptr;
            int w = 0;
            for (int i = 0; i < node->arg_count; i++) {
                AstNode *arg = node->args[i];

                if (vi >= 0 && i >= vi && forwarded_args(arg, &fwd)) {
                    for (int j = 0; j < fwd->count; j++) arg_values[w++] = fwd->items[j];
                    continue;
                }

                AstNode *ptype = (vi >= 0 && i >= vi) ? shape.params[vi]->type_expr : (i < shape.param_count) ? shape.params[i]->type_expr : nullptr;

                if (!ptype && i < shape.param_count && is_flagged(shape.params[i])) {
                    ptype = shape.params[i];
                }

                if ((arg->type == IDENT || arg->type == FIELD_ACCESS || arg->type == INDEX) && ptype && ptype->type == UNARY && ptype->op == TOK_STAR) {
                    Value *slot = resolve_place(arg);
                    arg_values[w++] = slot ? make_int((long)slot) : make_null();
                } else {
                    arg_values[w++] = eval_expected(arg, ptype, fn->closure);
                }
            }

            return call_function(fn, arg_values, w, nullptr, node->line, node->col, nullptr, node);
        }

        case UNARY: {
            if (node->op == TOK_AMP) {
                Value *target = resolve_place(node->operand);
                if (!target) return make_null();
                return make_int((long)target);
            }
            Value v = eval_expr(node->operand);
            switch (node->op) {
                case TOK_MINUS:
                    if (v.type == ValueType::Int)   return with_type(make_int(-v.as.i), v.ty);
                    if (v.type == ValueType::Float) return with_type(make_float(-v.as.f), v.ty);
                    print_err("unary");
                    return make_null();
                case TOK_TILDE:
                    if (v.type == ValueType::Int) return with_type(make_int(~v.as.i), v.ty);
                    print_err("bitwise_int_only");
                    return make_null();
                case TOK_NOT:
                    return make_bool(!is_truthy(v));
                default:
                    print_err("unhandled", (int)node->op);
                    return make_null();
            }
        }

        case BINARY: {
            TokenType op = node->op;

            if (op == TOK_AND) {
                if (!is_truthy(eval_expr(node->left))) return make_bool(false);
                return make_bool(is_truthy(eval_expr(node->right)));
            }
            if (op == TOK_OR) {
                if (is_truthy(eval_expr(node->left))) return make_bool(true);
                return make_bool(is_truthy(eval_expr(node->right)));
            }

            if (op == TOK_PIPE) {
                Value l = eval_expr(node->left);
                if (l.type == ValueType::Int) {
                    Value r = eval_expr(node->right);
                    if (r.type == ValueType::Int) return with_type(make_int(l.as.i | r.as.i), l.ty ? l.ty : r.ty);
                    return l;
                }
                if (l.type != ValueType::Null) return l;
                return eval_expr(node->right);
            }

            if (op == TOK_EQ || op == TOK_NEQ) {
                AstNode *left = node->left, *right = node->right;
                ValueType vt;
                AstNode *type_operand = nullptr, *value_operand = nullptr;
                bool is_custom_type = false;

                if (left->type == IDENT && ident_is_type_name(left->name, left->len, &vt)) {
                    type_operand = left; value_operand = right;
                } else if (right->type == IDENT && ident_is_type_name(right->name, right->len, &vt)) {
                    type_operand = right; value_operand = left;
                } else if (left->type == IDENT && find_struct_decl(left->name, left->len)) {
                    type_operand = left; value_operand = right; is_custom_type = true;
                } else if (right->type == IDENT && names_struct(right->name, right->len)) {
                    type_operand = right; value_operand = left; is_custom_type = true;
                }

                if (type_operand) {
                    Value v = eval_expr(value_operand);
                    bool matches;
                    if (is_custom_type) {
                        matches = false;
                        if (v.type == ValueType::Struct) {
                            ObjStruct *s = (ObjStruct*)v.as.obj;
                            matches = s->type_name && s->type_name_len == type_operand->len &&
                                strncmp(s->type_name, type_operand->name, type_operand->len) == 0;
                        }
                    } else if (v.type == ValueType::Fn) {
                        Value tv;
                        matches = env_get(global_env, type_operand->name, type_operand->len, &tv) &&
                            tv.type == ValueType::Fn && ((ObjFn*)tv.as.obj)->decl == ((ObjFn*)v.as.obj)->decl;
                    } else {
                        matches = (v.type == vt);
                        if (matches && (vt == ValueType::Int || vt == ValueType::Float)) {
                            unsigned char want = (unsigned char)(type_index(type_operand->name, type_operand->len) + 1);
                            unsigned char have = v.ty ? v.ty : (unsigned char)(type_index(vt == ValueType::Int ? "i32" : "f32", 3) + 1);
                            matches = (have == want);
                        }
                    }
                    return make_bool(op == TOK_EQ ? matches : !matches);
                }
                
                AstNode *sel = (left->type == FIELD_ACCESS && !left->object) ? left
                             : (right->type == FIELD_ACCESS && !right->object) ? right : nullptr;
                if (sel) {
                    AstNode *other = (sel == left) ? right : left;
                    EnvEntry *e = (other->type == IDENT) ? env_find(global_env, other->name, other->len) : nullptr;
                    bool eq = values_equal(eval_expected(sel, e ? e->type_annotation : nullptr), eval_expr(other));
                    return make_bool(op == TOK_EQ ? eq : !eq);
                }
            }

            Value l = eval_expr(node->left);
            Value r = eval_expr(node->right);

            if (op == TOK_EQ)  return make_bool(values_equal(l, r));
            if (op == TOK_NEQ) return make_bool(!values_equal(l, r));

            if (op == TOK_TILDE) return eval_concat(l, r);

            if (op == TOK_IN) {
                if (r.type != ValueType::Array) {
                    print_err("rhs_in");
                    return make_null();
                }
                ObjArray *a = (ObjArray*)r.as.obj;
                for (int i = 0; i < a->count; i++) {
                    Value entry = (a->keys[i].type != ValueType::Null) ? a->keys[i] : a->items[i];
                    if (values_equal(entry, l)) return make_bool(true);
                }
                return make_bool(false);
            }

            Value lc, rc;
            bool lok = coerce(l, &lc);
            bool rok = coerce(r, &rc);
            if (!lok || !rok) {
                if ((l.type == ValueType::Str && !lok) || (r.type == ValueType::Str && !rok)) {
                    print_err("coerce");
                } else {
                    print_err("math_gap", (int)op);
                }
                return make_null();
            }

            switch (op) {
                case TOK_LT:  return make_bool(as_double(lc) <  as_double(rc));
                case TOK_LTE: return make_bool(as_double(lc) <= as_double(rc));
                case TOK_GT:  return make_bool(as_double(lc) >  as_double(rc));
                case TOK_GTE: return make_bool(as_double(lc) >= as_double(rc));
                default: return eval_math(op, lc, rc);
            }
        }

        case POSTFIX: {
            if (node->op == TOK_STAR) {
                Value p = eval_expr(node->operand);
                if (p.type != ValueType::Int) { print_err("deref_type"); return make_null(); }
                return *(Value*)p.as.i;
            }
            AstNode *op_node = node->operand;
            TokenType math_op = (node->op == TOK_PLUSPLUS) ? TOK_PLUS : TOK_MINUS;
            Value old;

            if (op_node->type == FIELD_ACCESS || op_node->type == INDEX) {
                Value *slot = resolve_place(op_node);
                if (!slot) return make_null();
                old = *slot;
                *slot = value_copy(eval_math(math_op, old, make_int(1)));
                return old;
            }
            if (op_node->type != IDENT) {
                old = eval_expr(op_node);
                return eval_math(math_op, old, make_int(1));
            }

            const char *name = op_node->name; int len = op_node->len;
            if (!env_get(global_env, name, len, &old)) {
                print_err("undefined", len, name);
                return make_null();
            }
            env_assign(global_env, name, len, eval_math(math_op, old, make_int(1)));
            return old;
        }

        case IDENT: {
            Value v;
            if (env_get(global_env, node->name, node->len, &v) && !(v.type == ValueType::Fn && ((ObjFn*)v.as.obj)->is_native)) return v;

            ValueType vt;
            if (ident_is_type_name(node->name, node->len, &vt)) return make_str(node->name, node->len);
            print_err("undefined", node->len, node->name);
            return make_null();
        }

        case TERNARY:
            return is_truthy(eval_expr(node->cond))
                ? eval_expr(node->then_expr)
                : eval_expr(node->else_expr);

        case ARRAY_LIT: {
            ObjArray *a = (ObjArray*)arena_alloc(sizeof(ObjArray));
            a->obj.type = ValueType::Array;
            a->obj.refcount = 0;
            int n = node->count;
            a->keys = a->items = {};
            a->count = a->capacity = a->keyed = 0;
            array_needs_capacity(a, n);
            a->count = n;
            for (int i = 0; i < n; i++) {
                AstNode *elem = node->items[i];
                if (elem->type == ARRAY_ENTRY) {
                    a->keys[i]  = eval_expr(elem->key);
                    if (a->keys[i].type != ValueType::Null) a->keyed++;
                    a->items[i] = eval_expr(elem->value);
                } else {
                    a->keys[i]  = make_null();
                    a->items[i] = eval_expr(elem);
                }
            }
            Value v; v.type = ValueType::Array; v.as.obj = (Obj*)a;
            return v;
        }

        case INDEX: {
            Value *slot = resolve_place(node, false, nullptr, true);
            return slot ? *slot : make_null();
        }

        case FN_LIT: {
            ObjFn *fn = (ObjFn*)arena_alloc(sizeof(ObjFn));
            fn->is_native = false;
            fn->obj.type = ValueType::Fn;
            fn->obj.refcount = 0;
            fn->decl = node;
            fn->closure = build_closure_env();
            fn->file = current_file;
            fn->source = program_source;
            Value v; v.type = ValueType::Fn; v.as.obj = (Obj*)fn;
            return v;
        }

        case IF_STMT: {
            if (is_truthy(eval_expr(node->cond))) {
                return eval_block_as_expr(node->then_branch);
            }
            if (node->else_branch) {
                if (node->else_branch->type == IF_STMT) {
                    return eval_expr(node->else_branch);
                }
                return eval_block_as_expr(node->else_branch);
            }
            return make_null();
        }

        case STRUCT_LIT: {
            ObjStruct *s = (ObjStruct*)arena_alloc(sizeof(ObjStruct));
            s->obj.type = ValueType::Struct;
            s->obj.refcount = 0;
            s->type_name = nullptr;
            s->type_name_len = 0;
            s->ns_env = nullptr;
            int n = node->count;
            s->fields = n ? (StructField*)arena_alloc(sizeof(StructField) * n) : nullptr;
            s->count = s->capacity = n;
            Env *outer = global_env, *fields = env_new(outer);
            fields->loop_floor = outer->loop_floor;
            for (int i = 0; i < n; i++) {
                AstNode *f = node->fields[i];
                s->fields[i].name = f->name;
                s->fields[i].len = f->len;
                global_env = (f->value && f->value->type != FN_LIT) ? fields : outer;
                s->fields[i].value = f->value ? eval_expr(f->value)
                    : node->type_tok == TOK_FLAGS ? make_int(1L << i)
                    : node->type_tok != TOK_ENUM ? make_null()
                    : i == 0 ? make_int(0)
                    : s->fields[i - 1].value.type == ValueType::Int ? make_int(s->fields[i - 1].value.as.i + 1)
                    : make_null();
                env_define(fields, f->name, f->len, s->fields[i].value, true);
            }
            global_env = outer;
            env_release(fields);
            Value v; v.type = ValueType::Struct; v.as.obj = (Obj*)s;
            return v;
        }

        case FIELD_ACCESS: {
            if (!node->object) return eval_expected(node, nullptr);

            Value ns;
            if (node->object->type == FIELD_ACCESS && node->object->object
                && env_get(global_env, node->object->field, node->object->len, &ns)) {
                ObjFn *ns_fn = find_method(node->field, node->len, &ns);
                if (ns_fn) {
                    AstNode *recv = node->object->object;
                    return call_method(ns_fn, recv, auto_deref(recv, eval_expr(recv)), nullptr, 0, node->line, node->col);
                }
            }

            Value obj = auto_deref(node->object, eval_expr(node->object));
            Value *slot = struct_field_slot(obj, node->field, node->len);
            if (slot) return *slot;

            ObjFn *method_fn = find_method(node->field, node->len);
            if (method_fn) {
                return call_method(method_fn, node->object, obj, nullptr, 0, node->line, node->col);
            }
            if (obj.type == ValueType::Struct) print_err("no_field", node->len, node->field);
            else                               print_err("field_access");
            return make_null();
        }

        default:
            print_err("unhandled_node_type", (int)node->type);
            return make_null();
    }
}

static Value eval_block_as_expr(AstNode *block) {
    int n = block->stmt_count;
    for (int i = 0; i < n - 1; i++) {
        exec_stmt(block->stmts[i]);
    }
    if (n > 0) {
        AstNode *last = block->stmts[n - 1];
        if (last->type == EXPR_STMT) {
            AstNode *expr = last->expr;
            if (expr->type == CALL && expr->callee->type == FN_LIT &&
                expr->arg_count == 0) {
                return eval_expr(expr->callee);
            }
            return eval_expr(expr);
        }
        exec_stmt(last);
    }
    return make_null();
}

static Value* selector_search(AstNode *expr) {
    Value *found = nullptr;
    int matches = 0;
    for (Env *env = global_env; env; env = env->parent) {
        for (int u = -1; u < env->use_count; u++) {
            Env *in = u < 0 ? env : env->uses[u];
            for (int i = 0; i < in->count; i++) {
                EnvEntry *e = &in->entries[i];
                if (e->value.type != ValueType::Struct || !names_struct(e->name, e->len)) continue;
                Value *slot = struct_field_slot(e->value, expr->field, expr->len);
                if (!slot || slot == found) continue;
                found = slot;
                matches++;
            }
        }
    }
    if (matches == 1) return found;
    print_err(matches ? "selector_ambiguous" : "selector_variant", expr->len, expr->field);
    return nullptr;
}

static bool is_flagged(AstNode *param) {
    Value t;
    if (param->type_expr || !param->name || !env_get(global_env, param->name, param->len, &t)) return false;
    if (t.type != ValueType::Struct) return false;
    ObjStruct *s = (ObjStruct*)t.as.obj;
    return s->type_name_len == 6 && strncmp(s->type_name, "#flags", 6) == 0;
}

static Value eval_expected(AstNode *expr, AstNode *type, Env *fallback_env) {
    if (expr->type == BINARY && expr->op == TOK_PIPE
        && expr->right->type == FIELD_ACCESS && !expr->right->object) {
        Value l = eval_expected(expr->left, type, fallback_env);
        Value r = eval_expected(expr->right, type, fallback_env);
        if (l.type == ValueType::Int && r.type == ValueType::Int) {
            return with_type(make_int(l.as.i | r.as.i), l.ty ? l.ty : r.ty);
        }
        return l.type != ValueType::Null ? l : r;
    }
    if (expr->type != FIELD_ACCESS || expr->object) return eval_expr(expr);

    current_line = expr->line;
    current_col = expr->col;

    Value t;
    Env *type_env = fallback_env ? fallback_env : global_env;

    if (!type || (type->type != IDENT && type->type != PARAM) || !env_get(type_env, type->name, type->len, &t) || t.type != ValueType::Struct) {
        Value *slot = selector_search(expr);
        return slot ? *slot : make_null();
    }
    Value *slot = struct_field_slot(t, expr->field, expr->len);
    if (!slot) {
        print_err("no_field", expr->len, expr->field);
        return make_null();
    }
    return *slot;
}

static void run_defers(Env *env, int down_to = 0) {
    Env *saved = global_env;
    while (env->defer_count > down_to) {
        int i = --env->defer_count;
        AstNode *expr = env->defers[i];
        Env *denv = env->defer_envs[i];
        global_env = denv ? denv : env;
        eval_expr(expr);
        if (denv) env_release(denv);
    }
    global_env = saved;
}

static Value call_function(ObjFn *fn, Value *arg_values, int arg_count, Value *self, int call_line, int call_col, Value *out_self, AstNode *call_node) {
    if (call_line > 0) {
        current_line = call_line;
        current_col = call_col;
    }
    if (fn->is_native) {
        if (arg_count != fn->native_arity) {
            print_err("builtin_arity", fn->native_name_len, fn->native_name, fn->native_arity, arg_count);
            return make_null();
        }
        return fn->native(fn, arg_values);
    }

    FnShape shape = get_fn_shape(fn->decl);
    AstNode **params = shape.params;
    int param_count = shape.param_count;

    Scope scope = scope_open();

    Env *call_env = env_new(fn->closure);
    call_env->loop_floor = loop_stack_count;
    call_env->caller = global_env;
    call_env->call_name = shape.name;
    call_env->call_name_len = shape.len;
    call_env->call_line = call_line;
    call_env->call_col = call_col;
    call_env->call_file = current_file;
    call_env->call_source = program_source;
    
    int vi = -1;
    for (int i = 0; i < param_count; i++) {
        if (params[i]->is_variadic) {
            vi = i; break;
        }
    }
    int tail_count = (vi >= 0 && arg_count > vi) ? arg_count - vi : 0;

    Env *saved = global_env;
    global_env = call_env;

    if (vi >= 0 && params[vi]->type_expr) {
        AstNode *param = params[vi];
        for (int j = 0; j < tail_count; j++) {
            Value pv = arg_values[vi + j];
            Value coerced;
            if (pv.type == ValueType::Null) {
                if (call_node && call_node->arg_count == arg_count && vi + j < call_node->arg_count) {
                    current_line = call_node->args[vi + j]->line;
                    current_col = call_node->args[vi + j]->col;
                }
                global_env = saved;
                print_err("variadic_null", j + 1);
                return make_null();
            }
            if (!value_matches_type(param->type_expr, pv, &coerced)) {
                if (call_node && call_node->arg_count == arg_count && vi + j < call_node->arg_count) {
                    current_line = call_node->args[vi + j]->line;
                    current_col = call_node->args[vi + j]->col;
                }
                const char *tn;
                int tl;
                type_annotation_name(param->type_expr, &tn, &tl);
                global_env = saved;
                print_err("variadic_type_mismatch", j + 1, tl, tn, value_type_label(pv.type));
                return make_null();
            }
            arg_values[vi + j] = coerced;
        }
    }

    bind_implicits(call_env, self, true, vi >= 0 ? arg_values + vi : arg_values, vi >= 0 ? tail_count : arg_count);

    const char *saved_file = current_file;
    const char *saved_source = program_source;

    for (int i = 0; i < param_count; i++) {
        AstNode *param = params[i];

        if (param->is_variadic) break;

        Value pv;
        bool not_null = (i < arg_count) && arg_values[i].type != ValueType::Null;
        if (not_null) {
            pv = arg_values[i];
        } else if (param->value) {
            current_file = fn->file;
            program_source = fn->source;
            pv = eval_expected(param->value, param->type_expr);
            current_file = saved_file;
            program_source = saved_source;
            if (call_line > 0) {
                current_line = call_line;
                current_col = call_col;
            }
        } else if (i < arg_count) {
            pv = arg_values[i];
        } else if (is_flagged(param)) {
            pv = make_int(0);
        } else {
            global_env = saved;
            print_err("missing_arg", param->len, param->name);
            return make_null();
        }

        if (param->type_expr) {
            Value coerced;
            if (!value_matches_type(param->type_expr, pv, &coerced)) {
                if (call_node && i < call_node->arg_count) {
                    current_line = call_node->args[i]->line;
                    current_col = call_node->args[i]->col;
                }
                const char *tn;
                int tl;
                type_annotation_name(param->type_expr, &tn, &tl);
                global_env = saved;
                print_err("param_type_mismatch", param->len, param->name, tl, tn, value_type_label(pv.type));
                return make_null();
            }
            pv = coerced;
        }

        env_define(call_env, param->name, param->len, pv, false);
        env_set_type_annotation(call_env, param->name, param->len, param->type_expr);
    }

    current_file = fn->file;
    program_source = fn->source;

    AstNode *saved_return_type = return_type_expected;
    return_type_expected = shape.return_type;
    
    jmp_buf frame;
    jmp_buf *outer = error_handler;
    error_handler = &frame;
    if (setjmp(frame) != 0) {
        error_handler = outer;
        return_type_expected = saved_return_type;
        loop_stack_count = call_env->loop_floor;
        Value saved_err = last_error_value;
        run_defers(call_env);
        last_error_value = saved_err;
        current_file = saved_file;
        program_source = saved_source;
        global_env = saved;
        env_release(call_env);
        longjmp(*outer, 1);
    }

    AstNode *signal = exec_stmt(shape.body);
    return_type_expected = saved_return_type;

    bool returned_value = signal && signal->type == RETURN_STMT && signal->value;
    Value result = (signal && signal->type == RETURN_STMT) ? return_value : make_null();

    run_defers(call_env);

    error_handler = outer;

    if (out_self && self) *out_self = get_implicit("self");

    current_file = saved_file;
    program_source = saved_source;
    global_env = saved;

    if (shape.return_type) {
        if (!returned_value) {
            if (!type_is_void(shape.return_type)) {
                print_err("no_return_value");
                return make_null();
            }
        } else if (!return_type_matches(shape.return_type, result, &result)) {
            if (shape.return_type->type == IDENT) {
                const char *tname = shape.return_type->name;
                int tlen = shape.return_type->len;
                print_err("wrong_return_type", tlen, tname);
            } else {
                print_err("return_type_mismatch");
            }
            return make_null();
        }
    }

    bool has_priv_fn = false;
    for (int i = 0; i < call_env->count; i++) {
        if (call_env->entries[i].value.type == ValueType::Fn && !call_env->entries[i].is_const) {
            has_priv_fn = true;
            break;
        }
    }
    if (has_priv_fn && !returned_value) {
        ObjFrame *frame = (ObjFrame*)arena_alloc(sizeof(ObjFrame));
        frame->obj.type = ValueType::Frame;
        frame->obj.refcount = 0;
        frame->frame = call_env;
        frame->result = result;
        Value v; v.type = ValueType::Frame; v.as.obj = (Obj*)frame;
        result = v;
    }

    result = value_copy(result);
    bool self_rebound = out_self && self && out_self->as.obj != self->as.obj;
    if (self_rebound) {
        *out_self = value_copy(*out_self);
    }
    if (call_env->refcount > 1) {
        for (int i = 0; i < call_env->count; i++) {
            EnvEntry *e = &call_env->entries[i];
            if (!e->borrowed) continue;
            bool retain_self = e->len == 4 && strncmp(e->name, "self", 4) == 0
                && (e->value.type == ValueType::Struct || e->value.type == ValueType::Array)
                && e->value.as.obj->refcount > 0;
            if (retain_self) {
                e->value.as.obj->refcount++;
            } else {
                e->value = value_copy(e->value);
            }
            e->borrowed = false;
        }
    }
    env_release(call_env);
    scope_reset(&scope);
    value_drop(result);
    if (self_rebound) {
        value_drop(*out_self);
    }

    return result;
}

static Value call_method(ObjFn *fn, AstNode *receiver_expr, Value obj, Value *arg_values, int arg_count, int line, int col, AstNode *call_node) {
    Value out_self = obj;
    Value result = call_function(fn, arg_values, arg_count, &obj, line, col, &out_self, call_node);
    if (receiver_expr->type == IDENT) {
        EnvEntry *e = env_find(global_env, receiver_expr->name, receiver_expr->len);
        Value cur;
        bool held = e && env_get(global_env, receiver_expr->name, receiver_expr->len, &cur) && cur.as.obj == out_self.as.obj;
        if (e && !e->is_const && !held) {
            env_assign(global_env, receiver_expr->name, receiver_expr->len, out_self);
        }
    }
    return result;
}

static FnShape get_fn_shape(AstNode *decl) {
    if (decl->type == METHOD) {
        return {
            decl->params,
            decl->param_count,
            decl->name,
            decl->len,
            decl->return_type,
            decl->body
        };
    }
    return {
        decl->params,
        decl->param_count,
        decl->name,
        decl->len,
        decl->return_type,
        decl->body
    };
}

static bool forwarded_args(AstNode *arg, ObjArray **out) {
    if (arg->type != IDENT || arg->len != 4 || strncmp(arg->name, "args", 4) != 0) return false;
    Value v;
    if (!env_get(global_env, "args", 4, &v) || v.type != ValueType::Array) return false;
    ObjArray *pair = (ObjArray*)v.as.obj;
    if (pair->count != 2 || pair->items[1].type != ValueType::Array) return false;
    *out = (ObjArray*)pair->items[1].as.obj;
    return true;
}