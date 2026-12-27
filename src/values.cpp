static bool is_numeric(Value v) {
    return v.type == ValueType::Int || v.type == ValueType::Float;
}

static double as_double(Value v) {
    return v.type == ValueType::Float ? v.as.f : (double)v.as.i;
}

static bool is_truthy(Value v) {
    switch (v.type) {
        case ValueType::Null:  return false;
        case ValueType::Bool:  return v.as.b;
        case ValueType::Int:   return v.as.i != 0;
        case ValueType::Float: return v.as.f != 0.0;
        default: return true;
    }
}

static bool is_ident(AstNode *node, const char *name) {
    int len = (int)strlen(name);
    return node->type == IDENT && node->len == len
        && strncmp(node->name, name, (size_t)len) == 0;
}

static bool is_ext_annotation(AstNode *type_annotation) {
    return type_annotation && type_annotation->type == IDENT &&
        type_annotation->len == 3 && strncmp(type_annotation->name, "ext", 3) == 0;
}

static bool ident_is_type_name(const char *name, int len, ValueType *out_vt) {
    for (auto &t : type_names) {
        if (len == t.len && strncmp(name, t.name, t.len) == 0) {
            *out_vt = t.vt;
            return true;
        }
    }
    return false;
}

static int type_index(const char *name, int len) {
    for (int i = 0; i < (int)(sizeof(type_names) / sizeof(type_names[0])); i++)
        if (len == type_names[i].len && strncmp(name, type_names[i].name, len) == 0) return i;
    return -1;
}

static Value with_type(Value v, unsigned char ty) {
    if (!ty) return v;
    const char *n = type_names[ty - 1].name;
    int l = type_names[ty - 1].len;
    if (v.type == ValueType::Int) {
        v.as.i = truncate_int(v.as.i, n, l);
    } else if (v.type == ValueType::Float && l == 3 && strncmp(n, "f32", 3) == 0) {
        v.as.f = (double)(float)v.as.f;
    }
    v.ty = ty;
    return v;
}

static bool is_empty_or_null(Value v) {
    switch (v.type) {
        case ValueType::Null:  return true;
        case ValueType::Str:
        case ValueType::Rune:  return ((ObjStr*)v.as.obj)->len == 0;
        case ValueType::Array: return ((ObjArray*)v.as.obj)->count == 0;
        default:               return false;
    }
}

static bool values_equal(Value a, Value b) {
    bool a_text = (a.type == ValueType::Str || a.type == ValueType::Rune);
    bool b_text = (b.type == ValueType::Str || b.type == ValueType::Rune);
    if (a_text && b_text) {
        ObjStr *sa = (ObjStr*)a.as.obj, *sb = (ObjStr*)b.as.obj;
        return sa->len == sb->len && memcmp(sa->chars, sb->chars, (size_t)sa->len) == 0;
    }

    // Make null == empty value
    if (a.type == ValueType::Null || b.type == ValueType::Null) {
        return is_empty_or_null(a) && is_empty_or_null(b);
    }

    // Fix 0/1 == false/true bool comparisons
    if (a.type == ValueType::Bool && is_numeric(b)) return as_double(b) == (a.as.b ? 1.0 : 0.0);
    if (b.type == ValueType::Bool && is_numeric(a)) return as_double(a) == (b.as.b ? 1.0 : 0.0);

    if (a.type != b.type) {
        if (is_numeric(a) && is_numeric(b)) return as_double(a) == as_double(b);
        return false;
    }
    switch (a.type) {
        case ValueType::Null:  return true;
        case ValueType::Bool:  return a.as.b == b.as.b;
        case ValueType::Int:   return a.as.i == b.as.i;
        case ValueType::Float: return a.as.f == b.as.f;

        case ValueType::Array: {
            ObjArray *x = (ObjArray*)a.as.obj, *y = (ObjArray*)b.as.obj;
            if (x->count != y->count) return false;
            for (int i = 0; i < x->count; i++) {
                if (!values_equal(x->keys[i], y->keys[i]) || !values_equal(x->items[i], y->items[i])) return false;
            }
            return true;
        }
        case ValueType::Struct: {
            ObjStruct *x = (ObjStruct*)a.as.obj, *y = (ObjStruct*)b.as.obj;
            if (x->ns_env || y->ns_env) return x == y;
            if (x->count != y->count || x->type_name_len != y->type_name_len) return false;
            if (x->type_name_len && strncmp(x->type_name, y->type_name, x->type_name_len) != 0) return false;
            for (int i = 0; i < x->count; i++) {
                int j = 0;
                while (j < y->count && (y->fields[j].len != x->fields[i].len || strncmp(y->fields[j].name, x->fields[i].name, x->fields[i].len) != 0)) j++;
                if (j == y->count || !values_equal(x->fields[i].value, y->fields[j].value)) return false;
            }
            return true;
        }

        default: return false;
    }
}

static bool coerce(Value v, Value *out) {
    if (is_numeric(v)) { *out = v; return true; }
    if (v.type != ValueType::Str && v.type != ValueType::Rune) return false;

    ObjStr *s = (ObjStr*)v.as.obj;
    char *tmp = (char*)arena_alloc(s->len + 1);
    memcpy(tmp, s->chars, (size_t)s->len);
    tmp[s->len] = '\0';

    char *end;
    long i = strtol(tmp, &end, 10);
    if (end != tmp && end == tmp + s->len) {
        *out = make_int(i);
        return true;
    }

    double f = strtod(tmp, &end);
    if (end != tmp && end == tmp + s->len) {
        *out = make_float(f);
        return true;
    }

    return false;
}

static long truncate_int(long v, const char *tname, int tlen) {
    auto is_ty = [&](const char *s) { int l = (int)strlen(s); return tlen == l && strncmp(tname, s, l) == 0; };
    unsigned long uv = (unsigned long)v;

    auto sign_extend = [](unsigned long bits, unsigned long mask, unsigned long sign_bit) -> long {
        bits &= mask;
        if (bits & sign_bit) bits |= ~mask;
        return (long)bits;
    };

    if (is_ty("i8"))  return sign_extend(uv, 0xFFul,       0x80ul);
    if (is_ty("i16")) return sign_extend(uv, 0xFFFFul,     0x8000ul);
    if (is_ty("i32")) return sign_extend(uv, 0xFFFFFFFFul, 0x80000000ul);
    if (is_ty("u8"))  return (long)(uv & 0xFFul);
    if (is_ty("u16")) return (long)(uv & 0xFFFFul);
    if (is_ty("u32")) return (long)(uv & 0xFFFFFFFFul);
    return v;
}

static bool value_matches_type(AstNode *type_annotation, Value v, Value *out) {
    if (!type_annotation) { *out = v; return true; }

    if (type_annotation->type == ARRAY_TYPE) {
        if (v.type != ValueType::Array) return false;

        AstNode *element_type = type_annotation->element_type;

        if (is_ident(element_type, "value")) {
            *out = v;
            return true;
        }

        ObjArray *array = (ObjArray*)v.as.obj;
        for (int i = 0; i < array->count; i++) {
            Value ignored;
            if (!value_matches_type(element_type, array->items[i], &ignored)) {
                return false;
            }
        }

        *out = v;
        return true;
    }

    if (is_ext_annotation(type_annotation)) { *out = v; return true; }
    if (v.type == ValueType::Null) { *out = v; return true; }

    if (type_annotation->type == UNARY && type_annotation->op == TOK_STAR) {
        if (v.type != ValueType::Int) return false;
        AstNode *pointee = type_annotation->operand;
        if (pointee) {
            Value ignored;
            if (!value_matches_type(pointee, *(Value*)v.as.i, &ignored)) return false;
        }
        *out = v;
        return true;
    }

    ValueType expected_vt;
    if (ident_is_type_name(type_annotation->name, type_annotation->len, &expected_vt)) {
        const char *tname = type_annotation->name;
        int tlen = type_annotation->len;
        if (expected_vt == ValueType::Int) {
            Value c;
            if (!coerce(v, &c)) return false;
            long raw = (c.type == ValueType::Float) ? (long)c.as.f : c.as.i;
            *out = with_type(make_int(raw), type_index(tname, tlen) + 1);
            return true;
        }
        if (expected_vt == ValueType::Float) {
            Value c;
            if (!coerce(v, &c)) return false;
            double d = as_double(c);
            *out = with_type(make_float(d), type_index(tname, tlen) + 1);
            return true;
        }
        if ((expected_vt == ValueType::Str || expected_vt == ValueType::Rune) &&
            (v.type == ValueType::Str || v.type == ValueType::Rune)) {
            ObjStr *s = (ObjStr*)v.as.obj;
            if (expected_vt == ValueType::Rune && s->len != 1) return false;
            Value coerced; coerced.type = expected_vt; coerced.as.obj = v.as.obj;
            *out = coerced;
            return true;
        }

        if (expected_vt == ValueType::Bool && is_numeric(v)) {
            *out = make_bool(is_truthy(v));
            return true;
        }

        if (v.type != expected_vt) return false;
        if (is_ident(type_annotation, "enum")) {
            ObjStruct *s = (ObjStruct*)v.as.obj;
            for (int i = 0; i < s->count; i++)
                if (s->fields[i].value.type != ValueType::Int) return false;
        }
        *out = v;
        
        return true;
    }

    if (names_struct(type_annotation->name, type_annotation->len)) {
        Value t;
        if (v.type == ValueType::Int && env_get(global_env, type_annotation->name, type_annotation->len, &t)) {
            ObjStruct *e = (ObjStruct*)t.as.obj;
            long all = 0;
            for (int i = 0; i < e->count; i++) {
                if (e->fields[i].value.type != ValueType::Int) return false;
                if (e->fields[i].value.as.i == v.as.i) { *out = v; return true; }
                all |= e->fields[i].value.as.i;
            }
            *out = v;
            return e->type_name_len == 6 && strncmp(e->type_name, "#flags", 6) == 0 && !(v.as.i & ~all);
        }
        if (v.type != ValueType::Struct) return false;
        ObjStruct *s = (ObjStruct*)v.as.obj;
        bool ok = s->type_name && s->type_name_len == type_annotation->len &&
            strncmp(s->type_name, type_annotation->name, type_annotation->len) == 0;
        *out = v;
        return ok;
    }

    Value alias;
    bool bound = env_get(global_env, type_annotation->name, type_annotation->len, &alias);
    if (bound && alias.type == ValueType::Str) {
        ObjStr *s = (ObjStr*)alias.as.obj;
        AstNode tmp = *type_annotation;
        tmp.name = s->chars;
        tmp.len = s->len;
        return value_matches_type(&tmp, v, out);
    }
    if (bound && alias.type == ValueType::Fn) {
        for (auto &t : type_names) {
            Value tv;
            if (env_get(global_env, t.name, t.len, &tv) && tv.type == ValueType::Fn
                && ((ObjFn*)tv.as.obj)->decl == ((ObjFn*)alias.as.obj)->decl) {
                AstNode tmp = *type_annotation;
                tmp.name = t.name;
                tmp.len = t.len;
                return value_matches_type(&tmp, v, out);
            }
        }
    }

    *out = v;
    return true;
}

static bool type_is_void(AstNode *rt) {
    if (is_ident(rt, "void")) return true;
    if (rt->type == BINARY && rt->op == TOK_PIPE)
        return type_is_void(rt->left) || type_is_void(rt->right);
    return false;
}

static void set_returned_item(Value *out, Value original, int i, Value item) {
    if (out->as.obj == original.as.obj) *out = value_copy(original, false);
    ((ObjArray*)out->as.obj)->items[i] = item;
}

static bool return_type_matches(AstNode *return_type, Value result, Value *out, bool loose) {
    *out = result;
    if (is_ident(return_type, "void")) return result.type == ValueType::Null;

    if (return_type->type == ARRAY_TYPE) {
        if (result.type != ValueType::Array) return false;

        AstNode *element_type = return_type->element_type;
        if (is_ident(element_type, "value")) return true;

        ObjArray *array = (ObjArray*)result.as.obj;
        for (int i = 0; i < array->count; i++) {
            Value item;
            if (!return_type_matches(element_type, array->items[i], &item, loose)) return false;
            if (item.type != array->items[i].type) set_returned_item(out, result, i, item);
        }
        return true;
    }

    if (return_type->type == BINARY && return_type->op == TOK_PIPE) {
        if (return_type_matches(return_type->left, result, out, false)) return true;
        if (return_type_matches(return_type->right, result, out, false)) return true;
        if (!loose) return false;
        return return_type_matches(return_type->left, result, out, true) || return_type_matches(return_type->right, result, out, true);
    }
    if (return_type->type == RETURN_TYPE_LIST) {
        if (result.type != ValueType::Array) return false;
        ObjArray *a = (ObjArray*)result.as.obj;
        if (a->count != return_type->count) return false;
        for (int i = 0; i < a->count; i++) {
            Value item;
            if (!return_type_matches(return_type->types[i], a->items[i], &item, loose)) return false;
            if (item.type != a->items[i].type) set_returned_item(out, result, i, item);
        }
        return true;
    }

    if (return_type->type == UNARY && return_type->op == TOK_STAR) {
        return result.type == ValueType::Int;
    }

    ValueType expected_vt;
    if (ident_is_type_name(return_type->name, return_type->len, &expected_vt)) {
        if (loose && expected_vt == ValueType::Bool && is_numeric(result)) {
            *out = make_bool(is_truthy(result));
            return true;
        }
        return result.type == expected_vt;
    }

    if (names_struct(return_type->name, return_type->len)) {
        if (result.type == ValueType::Int) return value_matches_type(return_type, result, out);
        if (result.type != ValueType::Struct) return false;
        ObjStruct *s = (ObjStruct*)result.as.obj;
        return s->type_name && s->type_name_len == return_type->len && strncmp(s->type_name, return_type->name, return_type->len) == 0;
    }
    return true;
}

static Value eval_math(TokenType op, Value l, Value r) {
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
    
    bool both_int = (lc.type == ValueType::Int && rc.type == ValueType::Int);
    unsigned char ity = lc.ty ? lc.ty : rc.ty;
    unsigned char fty = (lc.type == ValueType::Float && lc.ty) ? lc.ty : (rc.type == ValueType::Float ? rc.ty : 0);

    switch (op) {
        case TOK_PLUS:
            return both_int ? with_type(make_int(lc.as.i + rc.as.i), ity) : with_type(make_float(as_double(lc) + as_double(rc)), fty);
        case TOK_MINUS:
            return both_int ? with_type(make_int(lc.as.i - rc.as.i), ity) : with_type(make_float(as_double(lc) - as_double(rc)), fty);
        case TOK_STAR:
            return both_int ? with_type(make_int(lc.as.i * rc.as.i), ity) : with_type(make_float(as_double(lc) * as_double(rc)), fty);
        case TOK_SLASH:
            if (as_double(rc) == 0.0) return with_type(make_float(as_double(lc) / as_double(rc)), fty);
            return both_int ? with_type(make_int(lc.as.i / rc.as.i), ity) : with_type(make_float(as_double(lc) / as_double(rc)), fty);
        case TOK_PERCENT:
            if (as_double(rc) == 0.0) return with_type(make_float(fmod(as_double(lc), as_double(rc))), fty);
            return both_int ? with_type(make_int(lc.as.i % rc.as.i), ity) : with_type(make_float(fmod(as_double(lc), as_double(rc))), fty);
        case TOK_AMP:
            if (!both_int) { print_err("bitwise_int_only"); return make_null(); }
            return with_type(make_int(lc.as.i & rc.as.i), ity);
        case TOK_CARET:
            if (!both_int) { print_err("bitwise_int_only"); return make_null(); }
            return with_type(make_int(lc.as.i ^ rc.as.i), ity);
        case TOK_SHL: {
            if (!both_int) { print_err("bitwise_int_only"); return make_null(); }
            uint64_t shifted = static_cast<uint64_t>(lc.as.i) << (static_cast<uint64_t>(rc.as.i) & 63);
            return with_type(make_int(static_cast<long int>(shifted)), ity);
        }
        case TOK_SHR: {
            if (!both_int) { print_err("bitwise_int_only"); return make_null(); }
            return with_type(make_int(lc.as.i >> (rc.as.i & 63)), ity);
        }
        default:
            print_err("unhandled_math_op", (int)op);
            return make_null();
    }
}

static Value eval_concat(Value l, Value r) {
    Value ls = make_str_from_value(l);
    Value rs = make_str_from_value(r);
    ObjStr *a = (ObjStr*)ls.as.obj, *b = (ObjStr*)rs.as.obj;
    int total = a->len + b->len;
    char *buf = (char*)arena_alloc(total);
    memcpy(buf, a->chars, a->len);
    memcpy(buf + a->len, b->chars, b->len);
    return make_str(buf, total);
}

static bool str_append_inplace(Value *slot, Value *parts, int count) {
    if (slot->type != ValueType::Str || !slot->as.obj->refcount) return false;
    ObjStr *a = (ObjStr*)slot->as.obj;

    const char *stack_ptrs[16];
    int stack_lens[16];
    const char **ptrs = count <= 16 ? stack_ptrs : (const char**)arena_alloc(sizeof(const char*) * count);
    int *lens = count <= 16 ? stack_lens : (int*)arena_alloc(sizeof(int) * count);

    long add = 0;
    for (int i = 0; i < count; i++) {
        Value rs = make_str_from_value(parts[i]);
        ObjStr *b = (ObjStr*)rs.as.obj;
        ptrs[i] = b->chars;
        lens[i] = b->len;
        add += b->len;
    }
    if (add == 0) return true;

    long total = (long)a->len + add;
    if (total > a->cap) {
        long new_cap = a->cap < 32 ? 32 : (long)a->cap * 2;
        if (new_cap < total) new_cap = total;
        if (new_cap > ARENA_MAX_ALLOC && total <= ARENA_MAX_ALLOC) new_cap = ARENA_MAX_ALLOC;
        char *buf = (char*)value_alloc((size_t)new_cap);
        if (a->len > 0) memcpy(buf, a->chars, a->len);
        pending_push((void*)a->chars, a->cap, epoch);
        a->chars = buf;
        a->cap = (int)new_cap;
    }

    int write = a->len;
    for (int i = 0; i < count; i++) {
        if (lens[i] > 0) {
            memcpy((char*)a->chars + write, ptrs[i], lens[i]);
            write += lens[i];
        }
    }
    a->len = write;
    return true;
}

static void array_needs_capacity(ObjArray *a, int needed) {
    if (needed <= a->capacity) return;
    long new_cap = a->capacity < 8 ? 8 : a->capacity * 2L;
    if (new_cap < needed) new_cap = needed;
    if (new_cap > VALUE_CHUNK_SLOTS) new_cap = (new_cap + VALUE_CHUNK_SLOTS - 1) / VALUE_CHUNK_SLOTS * VALUE_CHUNK_SLOTS;

    long born = a->obj.refcount ? a->obj.born : 0;
    int old_n = (a->capacity + VALUE_CHUNK_SLOTS - 1) / VALUE_CHUNK_SLOTS;
    long new_n = (new_cap + VALUE_CHUNK_SLOTS - 1) / VALUE_CHUNK_SLOTS;
    int keep = a->capacity / VALUE_CHUNK_SLOTS;    // full chunks stay where they are
    size_t size = sizeof(Value) * (new_cap < VALUE_CHUNK_SLOTS ? new_cap : VALUE_CHUNK_SLOTS);

    for (ValueChunks *c : { &a->items, &a->keys }) {
        Value **table = (Value**)(born ? value_alloc(sizeof(Value*) * new_n) : arena_alloc(sizeof(Value*) * new_n));
        for (int i = 0; i < new_n; i++) {
            table[i] = i < keep ? c->chunk[i] : (Value*)(born ? value_alloc(size) : arena_alloc(size));
        }
        if (!keep) {
            for (int i = 0; i < a->count; i++) {
                table[0][i] = c->chunk[0][i];
            }
        }
        if (born && old_n) {
            if (!keep) {
                pending_push(c->chunk[0], sizeof(Value) * a->capacity, born);
            }
            pending_push(c->chunk, sizeof(Value*) * old_n, born);
        }
        c->chunk = table;
    }
    a->capacity = (int)new_cap;
}

static void* grow_array(void *arr, int count, int *capacity, size_t elem_size, int min_cap) {
    if (count < *capacity) return arr;
    int new_cap = *capacity < min_cap ? min_cap : *capacity * 2;
    void *new_arr = value_alloc(elem_size * new_cap);
    if (arr) {
        memcpy(new_arr, arr, elem_size * (size_t)count);
        pending_push(arr, elem_size * *capacity, epoch);
    }
    *capacity = new_cap;
    return new_arr;
}

static int array_find_index(ObjArray *a, long target) {
    if (!a->keyed) {
        return (target >= 0 && target < a->count) ? (int)target : -1;
    }

    for (int i = 0; i < a->count; i++) {
        if (a->keys[i].type == ValueType::Int && a->keys[i].as.i == target) return i;
    }
    long seen = 0;
    for (int i = 0; i < a->count; i++) {
        if (a->keys[i].type == ValueType::Str || a->keys[i].type == ValueType::Rune ||
            a->keys[i].type == ValueType::Int) continue;
        if (seen == target) return i;
        seen++;
    }
    return -1;
}

void value_print(Value v, FILE *out) {
    switch (v.type) {
        case ValueType::Null:  fprintf(out, "null"); break;
        case ValueType::Bool:  fprintf(out, v.as.b ? "true" : "false"); break;
        case ValueType::Int:
            if (v.ty == type_index("u64", 3) + 1) {
                fprintf(out, "%lu", (unsigned long)v.as.i);
            } else {
                fprintf(out, "%ld", v.as.i);
            }
            break;
        case ValueType::Float: fprintf(out, "%g", v.as.f); break;
        case ValueType::Str: {
            ObjStr *s = (ObjStr*)v.as.obj;
            fwrite(s->chars, 1, (size_t)s->len, out);
            break;
        }
        case ValueType::Rune: {
            ObjStr *s = (ObjStr*)v.as.obj;
            fwrite(s->chars, 1, (size_t)s->len, out);
            break;
        }
        case ValueType::Struct: {
            ObjStruct *s = (ObjStruct*)v.as.obj;
            if (s->type_name) fwrite(s->type_name, 1, (size_t)s->type_name_len, out);
            fprintf(out, "{");
            for (int i = 0; i < s->count; i++) {
                if (i > 0) fprintf(out, ", ");
                fwrite(s->fields[i].name, 1, (size_t)s->fields[i].len, out);
                fprintf(out, ": ");
                Value fv = *struct_field_slot(v, s->fields[i].name, s->fields[i].len);
                if (fv.type == ValueType::Str) fprintf(out, "\"");
                value_print(fv, out);
                if (fv.type == ValueType::Str) fprintf(out, "\"");
            }
            fprintf(out, "}");
            break;
        }
        case ValueType::Array: {
            ObjArray *a = (ObjArray*)v.as.obj;
            fprintf(out, "[");
            for (int i = 0; i < a->count; i++) {
                if (i > 0) fprintf(out, ", ");
                if (a->keys[i].type == ValueType::Str || a->keys[i].type == ValueType::Rune) {
                    fprintf(out, "\"");
                    value_print(a->keys[i], out);
                    fprintf(out, "\": ");
                } else if (a->keys[i].type != ValueType::Null) {
                    value_print(a->keys[i], out);
                    fprintf(out, ": ");
                }
                if (a->items[i].type == ValueType::Str) fprintf(out, "\"");
                value_print(a->items[i], out);
                if (a->items[i].type == ValueType::Str) fprintf(out, "\"");
            }
            fprintf(out, "]");
            break;
        }
        case ValueType::Fn: fprintf(out, "[fn]"); break;
        default: print_err("unprintable", (int)v.type); break;
    }
}

static Value make_null() {
    Value v; v.type = ValueType::Null; v.as.i = 0; return v;
}
static Value make_bool(bool b) {
    Value v; v.type = ValueType::Bool; v.as.b = b; return v;
}
static Value make_int(long i) {
    Value v; v.type = ValueType::Int; v.as.i = i; v.ty = 0; return v;
}
static Value make_float(double f) {
    Value v; v.type = ValueType::Float; v.as.f = f; v.ty = 0; return v;
}
static Value make_str(const char *start, int len) {
    ObjStr *s = (ObjStr*)arena_alloc(sizeof(ObjStr));
    s->obj.type = ValueType::Str;
    s->obj.refcount = 0;
    s->chars = start;
    s->len = len;
    s->cap = len;
    Value v; v.type = ValueType::Str; v.as.obj = (Obj*)s;
    return v;
}
static Value make_rune(const char *start, int len) {
    ObjStr *s = (ObjStr*)arena_alloc(sizeof(ObjStr));
    s->obj.type = ValueType::Rune;
    s->obj.refcount = 0;
    s->chars = start;
    s->len = len;
    s->cap = len;
    Value v; v.type = ValueType::Rune; v.as.obj = (Obj*)s;
    return v;
}
static Value make_phrase(AstNode *node) {
    ObjPhrase *p = (ObjPhrase*)arena_alloc(sizeof(ObjPhrase));
    p->obj.type = ValueType::Phrase;
    p->obj.refcount = 0;
    p->node = node;
    Value v; v.type = ValueType::Phrase; v.as.obj = (Obj*)p;
    return v;
}

static Value make_str_from_value(Value v) {
    char buf[64];
    switch (v.type) {
        case ValueType::Null:  return make_str("null", 4);
        case ValueType::Bool:  return v.as.b ? make_str("true", 4) : make_str("false", 5);
        case ValueType::Int: {
            int n = (v.ty == type_index("u64", 3) + 1)
                ? snprintf(buf, sizeof(buf), "%lu", (unsigned long)v.as.i)
                : snprintf(buf, sizeof(buf), "%ld", v.as.i);
            char *heap = (char*)arena_alloc(n);
            memcpy(heap, buf, n);
            return make_str(heap, n);
        }
        case ValueType::Float: {
            int n = snprintf(buf, sizeof(buf), "%g", v.as.f);
            char *heap = (char*)arena_alloc(n);
            memcpy(heap, buf, n);
            return make_str(heap, n);
        }
        case ValueType::Str:
            return v;
        case ValueType::Rune: {
            ObjStr *s = (ObjStr*)v.as.obj;
            return make_str(s->chars, s->len);
        }
        case ValueType::Array:
        case ValueType::Struct: {
            char *buf = nullptr;
            size_t size = 0;
            FILE *stream = open_memstream(&buf, &size);
            value_print(v, stream);
            fclose(stream);
            char *heap = (char*)arena_alloc((int)size);
            memcpy(heap, buf, size);
            free(buf);
            return make_str(heap, (int)size);
        }
        case ValueType::Fn: return make_str("[fn]", 4);
        default:
            print_err("string_cast");
            return make_null();
    }
}

static Value make_ext_asset(AstNode *path_expr) {
    Value path_val = eval_expr(path_expr);
    if (path_val.type != ValueType::Str) {
        print_err("ext_not_str");
        return make_null();
    }
    ObjStr *ps = (ObjStr*)path_val.as.obj;
    std::string rel(ps->chars, (size_t)ps->len);
    fs::path full = fs::path(current_file).parent_path() / rel;

    bool exists = fs::exists(full);
    bool is_file = exists && fs::is_regular_file(full);
    long size = is_file ? (long)fs::file_size(full) : 0;
    std::string full_str = full.string();

    char *path_copy = (char*)arena_alloc((int)full_str.length());
    memcpy(path_copy, full_str.data(), full_str.length());

    ObjStruct *s = (ObjStruct*)arena_alloc(sizeof(ObjStruct));
    s->obj.type = ValueType::Struct;
    s->obj.refcount = 0;
    s->type_name = "ext";
    s->type_name_len = 3;
    s->ns_env = nullptr;
    s->fields = (StructField*)arena_alloc(sizeof(StructField) * 3);
    s->count = s->capacity = 3;
    s->fields[0].name = "path";   s->fields[0].len = 4; s->fields[0].value = make_str(path_copy, (int)full_str.length());
    s->fields[1].name = "exists"; s->fields[1].len = 6; s->fields[1].value = make_bool(exists);
    s->fields[2].name = "size";   s->fields[2].len = 4; s->fields[2].value = make_int(size);

    Value v; v.type = ValueType::Struct; v.as.obj = (Obj*)s;
    return v;
}