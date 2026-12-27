#include <map>
static std::string resolve_import(const std::string &path) {
    if (fs::path(path).extension() != ".vivi") {
        std::string lib_path = vivi.lib_dir + "/" + path;
        return fs::is_directory(lib_path) ? lib_path : lib_path + ".vivi";
    }
    fs::path rel = (fs::path(current_file).parent_path() / path).lexically_normal();
    return fs::exists(rel) ? rel.string() : fs::path(path).lexically_normal().string();
}

static std::map<std::string, ImportUnit> import_units;

static ImportUnit* load_import_unit(const std::string &path, const std::string &file_path, bool report) {
    auto it = import_units.find(file_path);
    if (it != import_units.end()) return it->second.program ? &it->second : nullptr;

    if (fs::is_directory(file_path)) {
        std::map<std::string, AstNode*> files;
        for (const auto &e : fs::directory_iterator(file_path)) {
            if (!e.is_regular_file() || e.path().extension() != ".vivi" || e.path().filename() == "_base.vivi") continue;
            std::string child = path + "/" + e.path().stem().string();
            char *heap_child = (char*)arena_alloc(child.length() + 1, &g_ast_arena);
            memcpy(heap_child, child.c_str(), child.length() + 1);
            files[child] = make_import(heap_child, (int)child.length(), nullptr, 0, current_line, current_col);
        }
        AstList stmts;
        ast_list_init(&stmts);
        for (auto &f : files) ast_list_push(&stmts, f.second);
        ImportUnit &u = import_units[file_path];
        u = { make_program(&stmts, current_line, current_col), current_file, program_source, nullptr, nullptr };
        return &u;
    }

    std::string source;
    if (!read_file(file_path.c_str(), source)) {
        if (report) print_err("cant_find_import", path.c_str());
        return nullptr;
    }
    char *heap_source = (char*)arena_alloc((int)source.length() + 1, &g_ast_arena);
    memcpy(heap_source, source.c_str(), source.length() + 1);
    char *heap_path = (char*)arena_alloc((int)file_path.length() + 1, &g_ast_arena);
    memcpy(heap_path, file_path.c_str(), file_path.length() + 1);

    const char *saved_file = current_file;
    const char *saved_source = program_source;
    current_file = heap_path;
    program_source = heap_source;

    Lexer lx = { heap_source, heap_source, 1, 1 };
    Parser p = {};
    p.lx = &lx;
    p.had_error = false;
    p.lookahead_count = 0;
    parser_advance(&p);
    AstNode *prog = parse_program(&p);
    bool bad = p.had_error;
    if (bad && report) print_err("import_parse_err", path.c_str());

    current_file = saved_file;
    program_source = saved_source;

    if (bad) {
        import_units[file_path] = { nullptr, heap_path, heap_source, nullptr, nullptr };
        return nullptr;
    }

    ImportUnit &u = import_units[file_path];
    u = { prog, heap_path, heap_source, nullptr, nullptr };
    return &u;
}


static AstNode* exec_stmt(AstNode *node) {
    current_line = node->line;
    current_col = node->col;

    switch (node->type) {
        case IMPORT: {
            std::string path(node->path, (size_t)node->path_len);
            std::string file_path = resolve_import(path);
            bool should_namespace = node->alias != nullptr;
            bool is_discard = should_namespace && node->alias_len == 1 && node->alias[0] == '_';

            if (should_namespace && !is_discard) {
                EnvEntry *existing = env_find_local(global_env, node->alias, node->alias_len);
                if (existing && existing->is_const) {
                    return nullptr;
                }
            }

            if (!should_namespace) {
                ImportUnit *u = load_import_unit(path, file_path, true);
                if (!u) return nullptr;
                if (u->program->is_proctime) {
                    Env *hidden = u->hidden;
                    for (Env *e = global_env; e && hidden; e = e->parent) {
                        if (e == hidden) hidden = nullptr;
                        for (int i = 0; hidden && i < e->use_count; i++)
                            if (e->uses[i] == hidden) hidden = nullptr;
                    }
                    if (!hidden) return nullptr;
                    if (global_env != hidden->parent) {
                        global_env->uses = (Env**)grow_array(global_env->uses, global_env->use_count, &global_env->use_capacity, sizeof(Env*), 4);
                        global_env->uses[global_env->use_count++] = hidden;
                        return nullptr;
                    }
                    for (int i = 0; i < hidden->count; i++) {
                        EnvEntry *e = &hidden->entries[i];
                        if (env_find_local(global_env, e->name, e->len)) {
                            print_err(e->is_const ? "immut_redecl" : "mut_redecl", e->len, e->name);
                            continue;
                        }
                        global_env->entries = (EnvEntry*)grow_array(global_env->entries, global_env->count, &global_env->capacity, sizeof(EnvEntry), 8);
                        global_env->entries[global_env->count++] = *e;
                        env_index_insert(global_env, global_env->count - 1);
                    }
                    hidden->count = 0;
                    if (hidden->hash_slots) env_index_rebuild(hidden);
                    u->hidden = nullptr;
                    return nullptr;
                }
                u->program->is_proctime = true;
                if (!u->env) {
                    Env *home = global_env;
                    if (scope_env && global_env == scope_env) {
                        home = u->hidden = env_new(scope_env->parent);
                        scope_env->uses = (Env**)grow_array(scope_env->uses, scope_env->use_count, &scope_env->use_capacity, sizeof(Env*), 4);
                        scope_env->uses[scope_env->use_count++] = home;
                    }
                    u->env = env_new(home);
                }
                Env *saved_env = global_env, *saved_scope = scope_env;
                const char *saved_file = current_file;
                const char *saved_source = program_source;
                global_env = u->env->parent;
                scope_env = u->env;
                global_env->uses = (Env**)grow_array(global_env->uses, global_env->use_count, &global_env->use_capacity, sizeof(Env*), 4);
                global_env->uses[global_env->use_count++] = u->env;
                current_file = u->path;
                program_source = u->source;
                for (int i = 0; i < u->program->stmt_count; i++) {
                    exec_stmt(u->program->stmts[i]);
                }

                for (int k = 0; k < global_env->use_count; k++) {
                    if (global_env->uses[k] == u->env) {
                        global_env->uses[k] = global_env->uses[--global_env->use_count];
                        break;
                    }
                }

                global_env = saved_env;
                scope_env = saved_scope;
                current_file = saved_file;
                program_source = saved_source;
                return nullptr;
            }

            Env *saved = global_env;
            Env *module_env = env_new(root_env);
            const char *saved_file = current_file;
            const char *saved_source = program_source;
            ImportUnit *dir = fs::is_directory(file_path) ? load_import_unit(path, file_path, true) : nullptr;
            int file_count = dir ? dir->program->stmt_count : 1;

            for (int f = 0; f < file_count; f++) {
                std::string name = dir ? std::string(dir->program->stmts[f]->path, (size_t)dir->program->stmts[f]->path_len) : path;
                std::string file = dir ? resolve_import(name) : file_path;

                std::string source;
                if (!read_file(file.c_str(), source)) {
                    print_err("cant_find_import", name.c_str());
                    current_file = saved_file;
                    program_source = saved_source;
                    env_release(module_env);
                    return nullptr;
                }

                char *heap_source = (char*)arena_alloc((int)source.length() + 1, &g_ast_arena);
                memcpy(heap_source, source.c_str(), source.length() + 1);

                char *heap_path = (char*)arena_alloc((int)file.length() + 1, &g_ast_arena);
                memcpy(heap_path, file.c_str(), file.length() + 1);

                current_file = heap_path;
                program_source = heap_source;

                Lexer import_lx = { heap_source, heap_source, 1, 1 };
                Parser import_p = {};
                import_p.lx = &import_lx;
                import_p.had_error = false;
                import_p.lookahead_count = 0;
                parser_advance(&import_p);
                AstNode *import_program = parse_program(&import_p);
                if (import_p.had_error) {
                    print_err("import_parse_err", name.c_str());
                    current_file = saved_file;
                    program_source = saved_source;
                    env_release(module_env);
                    return nullptr;
                }

                global_env = module_env;
                Env *saved_scope = scope_env;
                scope_env = env_new(module_env);

                module_env->uses = (Env**)grow_array(module_env->uses, module_env->use_count, &module_env->use_capacity, sizeof(Env*), 4);
                module_env->uses[module_env->use_count++] = scope_env;

                bool saved_in_exec = in_exec;
                int errors_before = error_count;
                in_exec = false;
                run_proctime(import_program, true);
                expand_words(import_program);
                pt_check_structure(import_program);
                in_exec = saved_in_exec;

                if (error_count > errors_before) {
                    for (int k = 0; k < module_env->use_count; k++) {
                        if (module_env->uses[k] == scope_env) {
                            module_env->uses[k] = module_env->uses[--module_env->use_count];
                            break;
                        }
                    }
                    global_env = saved;
                    scope_env = saved_scope;
                    current_file = saved_file;
                    program_source = saved_source;
                    env_release(module_env);
                    if (saved_in_exec) {
                        if (pending_errors) {
                            fclose(pending_errors);
                            pending_errors = nullptr;
                            if (try_depth == 0) fwrite(pending_errors_buf, 1, pending_errors_size, stderr);
                            free(pending_errors_buf);
                            pending_errors_buf = nullptr;
                            pending_errors_size = 0;
                        }
                        if (try_depth > 0) longjmp(*error_handler, 1);
                        const CliPalette &cp = cli_palette(stderr);
                        fprintf(stderr, "\n%s×%s %s%d error(s) found%s %s:: not running.%s\n\n",
                                cp.err, cp.rst, cp.hi, error_count - errors_before, cp.rst, cp.dim, cp.rst);
                        exit(CODE_USAGE);
                    }
                    return nullptr;
                }

                for (int i = 0; i < import_program->stmt_count; i++) {
                    exec_stmt(import_program->stmts[i]);
                }

                for (int k = 0; k < module_env->use_count; k++) {
                    if (module_env->uses[k] == scope_env) {
                        module_env->uses[k] = module_env->uses[--module_env->use_count];
                        break;
                    }
                }

                global_env = saved;
                scope_env = saved_scope;
            }

            run_defers(module_env);

            current_file = saved_file;
            program_source = saved_source;

            current_file = saved_file;
            program_source = saved_source;

            ObjStruct *ns = (ObjStruct*)arena_alloc(sizeof(ObjStruct));

            if (is_discard) {
                env_release(module_env);
                return nullptr;
            }

            ns->obj.type = ValueType::Struct;
            ns->obj.refcount = 0;
            ns->type_name = nullptr;
            ns->type_name_len = 0;
            ns->ns_env = module_env;
            ns->fields = module_env->count ? (StructField*)arena_alloc(sizeof(StructField) * module_env->count) : nullptr;
            ns->count = ns->capacity = module_env->count;
            for (int i = 0; i < module_env->count; i++) {
                ns->fields[i].name = module_env->entries[i].name;
                ns->fields[i].len = module_env->entries[i].len;
                ns->fields[i].value = module_env->entries[i].value;
            }
            Value ns_val; ns_val.type = ValueType::Struct; ns_val.as.obj = (Obj*)ns;

            env_define(global_env, node->alias, node->alias_len, ns_val, true);
            return nullptr;
        }

        case EXPR_STMT: eval_expr(node->expr); return nullptr;

        case DESTRUCTURE_DECL: {
            if (node->is_proctime) return nullptr;
            Value rhs = eval_expr(node->value);
            int target_count = node->target_count;
            bool is_const = node->is_immutable;
            bool check_redeclare = !node->is_static && (loop_stack_count <= global_env->loop_floor);

            if (rhs.type != ValueType::Array && rhs.type != ValueType::Struct) {
                print_err("cant_destructure");
                return nullptr;
            }

            ObjArray *a = rhs.type == ValueType::Array ? (ObjArray*)rhs.as.obj : nullptr;
            ObjStruct *s = rhs.type == ValueType::Struct ? (ObjStruct*)rhs.as.obj : nullptr;
            int value_count = a ? a->count : s->count;

            if (value_count != target_count) {
                print_err("destructure_val_mismatch", target_count, value_count);
                return nullptr;
            }

            for (int i = 0; i < target_count; i++) {
                AstNode *target = node->targets[i];
                const char *name = target->name;
                int len = target->len;

                if (node->type_tok == TOK_ASSIGN) {
                    Value v = a ? a->items[i] : *struct_field_slot(rhs, s->fields[i].name, s->fields[i].len);
                    EnvEntry *entry = env_find(global_env, name, len);
                    if (entry && entry->type_annotation) {
                        Value coerced;
                        if (!value_matches_type(entry->type_annotation, v, &coerced)) {
                            err_type_mismatch(entry->type_annotation, v);
                            return nullptr;
                        }
                        v = coerced;
                    }
                    env_assign(global_env, name, len, v);
                    continue;
                }

                if (node->is_static && target->static_slot) {
                    ObjVar *box = (ObjVar*)target->static_slot;
                    env_define(global_env, name, len, box->value, is_const, is_const, false, target->static_slot);
                    env_set_type_annotation(global_env, name, len, target->type_expr);
                    continue;
                }

                if (check_redeclare && env_find_local(global_env, name, len)) {
                    print_err(is_const ? "immut_redecl" : "mut_redecl", len, name);
                    return nullptr;
                }

                Value v = a ? a->items[i] : *struct_field_slot(rhs, s->fields[i].name, s->fields[i].len);
                AstNode *type_annotation = target->type_expr;
                if (type_annotation) {
                    if (is_ident(type_annotation, "void")) {
                        current_line = type_annotation->line;
                        current_col = type_annotation->col;
                        print_err("void_decl");
                        return nullptr;
                    }
                    Value coerced;
                    if (!value_matches_type(type_annotation, v, &coerced)) {
                        err_type_mismatch(type_annotation, v);
                        return nullptr;
                    }
                    v = coerced;
                }

                void *box = nullptr;
                if (node->is_static) {
                    ObjVar *ov = (ObjVar*)value_alloc(sizeof(ObjVar));
                    ov->obj.type = v.type;
                    ov->obj.refcount = 0;
                    ov->value = v = value_copy(v);
                    target->static_slot = ov;
                    box = target->static_slot;
                }

                env_define(global_env, name, len, v, is_const, is_const, node->is_local, box);
                env_set_type_annotation(global_env, name, len, type_annotation);
            }
            return nullptr;
        }

        case IMMUT_DECL:
        case MUT_DECL: {
            if (node->is_proctime) return nullptr;
            bool is_const = (node->type == IMMUT_DECL);

            if (node->is_static && node->static_slot) {
                ObjVar *box = (ObjVar*)node->static_slot;
                env_define(global_env, node->name, node->len, box->value, is_const, is_const, false, node->static_slot);
                env_set_type_annotation(global_env, node->name, node->len, node->has_type_annotation ? node->type_annotation : nullptr);
                return nullptr;
            }

            if (!node->is_static && loop_stack_count <= global_env->loop_floor) {
                EnvEntry *existing = env_find_local(global_env, node->name, node->len);
                if (existing) {
                    if (existing->value.type == ValueType::Fn && ((ObjFn*)existing->value.as.obj)->is_native) {
                        print_err("reserved", node->len, node->name);
                    } else {
                        print_err(is_const ? "immut_redecl" : "mut_redecl", node->len, node->name);
                    }
                    return nullptr;
                }
            }

            AstNode *type_annotation = node->has_type_annotation ? node->type_annotation : nullptr;
            if (type_annotation && is_ident(type_annotation, "void")) {
                current_line = type_annotation->line;
                current_col = type_annotation->col;
                print_err("void_decl");
                return nullptr;
            }

            Value v;
            if (!node->value) {
                v = make_null();
            } else if (is_ext_annotation(type_annotation)) {
                v = make_ext_asset(node->value);
            } else {
                if (node->value->type == STRUCT_LIT && !is_struct_body(node)) {
                    node->value->type_tok = node->type_tok == TOK_FLAGS ? TOK_FLAGS : TOK_ENUM;
                }
                v = eval_expected(node->value, type_annotation);
            }

            if (node->value && node->value->type == STRUCT_LIT && v.type == ValueType::Struct) {
                if (!enum_fields(node, (ObjStruct*)v.as.obj)) return nullptr;
            }

            ValueType field_vt;
            if (type_annotation && type_annotation->type == IDENT && v.type == ValueType::Struct
                && ident_is_type_name(type_annotation->name, type_annotation->len, &field_vt)
                && field_vt != ValueType::Struct && field_vt != ValueType::Array) {
                ObjStruct *s = (ObjStruct*)v.as.obj;
                for (int i = 0; i < s->count; i++) {
                    Value coerced;
                    if (!value_matches_type(type_annotation, s->fields[i].value, &coerced)) {
                        err_type_mismatch(type_annotation, s->fields[i].value);
                        return nullptr;
                    }
                    s->fields[i].value = coerced;
                }
            } else if (node->value && type_annotation && !is_ext_annotation(type_annotation) && !node->type_size) {
                Value coerced;
                if (!value_matches_type(type_annotation, v, &coerced)) {
                    err_type_mismatch(type_annotation, v);
                    return nullptr;
                }
                v = coerced;
            }

            if (node->type_size) {
                Value sz = eval_expr(node->type_size);
                if (sz.type != ValueType::Int || sz.as.i < 0) {
                    print_err("bad_array_size", node->len, node->name);
                    return nullptr;
                }
                int n = (int)sz.as.i;
                ObjArray *a = (ObjArray*)arena_alloc(sizeof(ObjArray));
                a->obj.type = ValueType::Array;
                a->obj.refcount = 0;
                a->keys = a->items = {};
                a->count = a->capacity = a->keyed = 0;
                array_needs_capacity(a, n);
                a->count = n;
                for (int i = 0; i < n; i++) {
                    a->keys[i]  = make_null();
                    a->items[i] = value_copy(v, false);
                }
                v.type = ValueType::Array;
                v.as.obj = (Obj*)a;
            }

            void *box = nullptr;
            if (node->is_static) {
                ObjVar *ov = (ObjVar*)value_alloc(sizeof(ObjVar));
                ov->obj.type = v.type;
                ov->obj.refcount = 0;
                ov->value = v = value_copy(v);
                node->static_slot = ov;
                box = node->static_slot;
            }

            env_define(global_env, node->name, node->len, v, is_const, is_const, node->is_local, box);
            env_set_type_annotation(global_env, node->name, node->len, type_annotation);
            return nullptr;
        }
        
        case ASSIGN: {
            if (node->target->type == FIELD_ACCESS || node->target->type == INDEX) {
                bool fresh;
                Value *slot = resolve_place(node->target, true, &fresh);
                if (!slot) return nullptr;
                if (!fresh && try_str_append(slot, node->target, node->op, node->value)) return nullptr;
                assign_apply(slot, node->op, eval_expr(node->value), fresh);
                return nullptr;
            }

            if (node->target->type == POSTFIX && node->target->op == TOK_STAR) {
                Value p = eval_expr(node->target->operand);
                if (p.type != ValueType::Int) { print_err("deref_type"); return nullptr; }
                Value *slot = (Value*)p.as.i;
                if (try_str_append(slot, node->target, node->op, node->value)) return nullptr;
                assign_apply(slot, node->op, eval_expr(node->value), false);
                return nullptr;
            }

            if (node->target->type != IDENT) {
                print_err("ident_assignment");
                return nullptr;
            }
            const char *name = node->target->name;
            int len = node->target->len;
            TokenType op = node->op;

            EnvEntry *target_entry = env_find(global_env, name, len);
            if (node->is_method) {
                register_method(name, len);
            } else if (target_entry) {
                Value cur = target_entry->static_box ? ((ObjVar*)target_entry->static_box)->value : target_entry->value;
                if (cur.type == ValueType::Fn && find_method(name, len)) {
                    unregister_method(name, len);
                }
            }

            if (target_entry && !target_entry->is_const && !target_entry->borrowed
                && (!target_entry->type_annotation || is_ident(target_entry->type_annotation, "string"))) {
                Value *slot = target_entry->static_box ? &((ObjVar*)target_entry->static_box)->value : &target_entry->value;
                if (try_str_append(slot, node->target, op, node->value)) return nullptr;
            }

            Value rhs = eval_expected(node->value, target_entry ? target_entry->type_annotation : nullptr);

            EnvEntry *entry = env_find(global_env, name, len);

            Value result = rhs;
            if (op != TOK_ASSIGN) {
                if (!entry) {
                    print_err("undefined", len, name);
                    return nullptr;
                }
                Value old = entry->static_box ? ((ObjVar*)entry->static_box)->value : entry->value;
                result = assign_op_eval(op, old, rhs);
            }

            if (entry && entry->type_annotation) {
                Value coerced;
                if (!value_matches_type(entry->type_annotation, result, &coerced)) {
                    err_type_mismatch(entry->type_annotation, result);
                    return nullptr;
                }
                result = coerced;
            }

            env_assign(global_env, name, len, result);
            return nullptr;
        }

        case BLOCK: {
            Env *env = global_env;
            int count_before = env->count;
            AstNode *result = nullptr;

            for (int i = 0; i < node->stmt_count; i++) {
                int before = error_count;
                AstNode *signal = exec_stmt(node->stmts[i]);
                if (signal) { result = signal; break; }
                if (error_count > before) break;
            }

            int write = count_before;
            for (int i = count_before; i < env->count; i++) {
                if (!env->entries[i].is_local) {
                    env->entries[write++] = env->entries[i];
                } else if (!env->entries[i].borrowed && !env->entries[i].static_box) {
                    value_drop(env->entries[i].value);
                }
            }
            if (write != env->count) {
                env->count = write;
                if (env->hash_slots) env_index_rebuild(env);
            }

            return result;
        }

        case SCOPE: {
            if (node->is_proctime) return nullptr;
            Env *saved = global_env;
            if (node->is_local && scope_env) global_env = scope_env;
            AstNode *signal = nullptr;
            for (int i = 0; i < node->stmt_count && !signal; i++) signal = exec_stmt(node->stmts[i]);
            global_env = saved;
            return signal;
        }
        
        case NOTE: return nullptr;

        case TYPE_BLOCK: {
            for (int i = 0; i < node->decl_count; i++) {
                AstNode *signal = exec_stmt(node->decls[i]);
                if (signal) return signal;
            }
            return nullptr;
        }

        case IF_STMT: {
            if (is_truthy(eval_expr(node->cond))) return exec_stmt(node->then_branch);
            if (node->else_branch) return exec_stmt(node->else_branch);
            return nullptr;
        }

        case WHILE_STMT: {
            LoopFrame frame;
            frame.var_count = 0;
            loop_stack_push(frame);

            Scope scope = scope_open();
            while (scope_reset(&scope), is_truthy(eval_expr(node->cond))) {
                AstNode *signal = exec_stmt(node->body);
                if (signal) {
                    if (signal->type == BREAK_STMT) break;
                    if (signal->type == CONTINUE_STMT) continue;
                    loop_stack_count--;
                    return signal;
                }
            }
            loop_stack_count--;
            return nullptr;
        }

        case FOR_CSTYLE: {
            LoopFrame frame;
            frame.var_count = 1;
            frame.vars[0].name = node->init->name;
            frame.vars[0].len  = node->init->len;
            loop_stack_push(frame);

            exec_stmt(node->init);

            Scope scope = scope_open();
            while (scope_reset(&scope), is_truthy(eval_expr(node->cond))) {
                AstNode *signal = exec_stmt(node->body);
                if (signal) {
                    if (signal->type == BREAK_STMT) break;
                    if (signal->type == CONTINUE_STMT) {
                        eval_expr(node->incr);
                        continue;
                    }
                    loop_stack_count--;
                    return signal;
                }
                eval_expr(node->incr);
            }
            loop_stack_count--;
            return nullptr;
        }

        case FOR_RANGE:
        case FOR_IN: {
            if (node->type == FOR_RANGE || !node->key_name) {
                bool range = (node->type == FOR_RANGE);
                long lo = 0, hi = -1;
                if (range) {
                    Value start_v = eval_expr(node->start);
                    Value end_v   = eval_expr(node->end);
                    if (start_v.type != ValueType::Int || end_v.type != ValueType::Int) {
                        print_err("for_range");
                        return nullptr;
                    }
                    lo = start_v.as.i;
                    hi = end_v.as.i;
                }

                Value iterable = range ? make_null() : eval_expr(node->iterable);
                ObjArray  *arr = (iterable.type == ValueType::Array)  ? (ObjArray*)iterable.as.obj  : nullptr;
                ObjStruct *st  = (iterable.type == ValueType::Struct) ? (ObjStruct*)iterable.as.obj : nullptr;
                ObjStr    *str = (iterable.type == ValueType::Str || iterable.type == ValueType::Rune) ? (ObjStr*)iterable.as.obj : nullptr;
                if (!range && !arr && !st && !str) { print_err("for_in"); return nullptr; }

                // capture outer values
                Value outer_i = get_implicit("i"), outer_ix = get_implicit("ix");
                EnvEntry *outer_ixe = env_find_local(global_env, "ix", 2);
                bool outer_borrowed = outer_ixe ? outer_ixe->borrowed : false;
                if (outer_i.type == ValueType::Int && !outer_borrowed) {
                    outer_ix = value_copy(outer_ix, false);
                }

                LoopFrame frame;
                frame.var_count = 0;
                Value none = make_null();

                for (const Implicit &implicit : implicit_table) {
                    Value v;
                    if (frame.var_count == 2 || !implicit.make(nullptr, false, &none, 0, &v)) continue;
                    frame.vars[frame.var_count].name = implicit.name;
                    frame.vars[frame.var_count].len  = implicit.len;
                    frame.var_count++;
                }
                loop_stack_push(frame);

                bool mut_st = st && !st->ns_env && !(node->iterable->type == IDENT && names_struct(node->iterable->name, node->iterable->len));
                AstNode *result = nullptr;
                Scope scope = scope_open();
                for (long k = 0; k < (range ? hi - lo + 1 : arr ? arr->count : st ? st->count : str->len); k++) {
                    scope_reset(&scope);
                    Value made = range ? make_int(lo + k)
                               : str   ? make_rune(str->chars + k, 1)
                               : (st && !mut_st) ? value_copy(*struct_field_slot(iterable, st->fields[k].name, st->fields[k].len), false)
                               : make_null();
                    Value *item = arr    ? &arr->items[k]
                                : mut_st ? struct_field_slot(iterable, st->fields[k].name, st->fields[k].len)
                                :          &made;

                    bind_implicits(global_env, nullptr, false, item, (int)k);

                    AstNode *signal = exec_stmt(node->body);

                    // write back only if ix was reassigned
                    EnvEntry *ixe = env_find_local(global_env, "ix", 2);
                    if (ixe && !ixe->borrowed) {
                        if (arr && k < arr->count) {
                            Value ix = value_copy(ixe->value, arr->obj.refcount);
                            value_drop(arr->items[k]);
                            arr->items[k] = ix;
                        }
                        if (mut_st && k < st->count) {
                            Value ix = value_copy(ixe->value, st->obj.refcount);
                            value_drop(st->fields[k].value);
                            st->fields[k].value = ix;
                        }
                    }

                    if (signal) {
                        if (signal->type == BREAK_STMT) break;
                        if (signal->type == CONTINUE_STMT) continue;
                        result = signal;
                        break;
                    }
                }
                loop_stack_count--;
                if (outer_i.type == ValueType::Int) {
                    bind_implicits(global_env, nullptr, false, &outer_ix, (int)outer_i.as.i);
                    if (!outer_borrowed) {
                        env_define(global_env, "ix", 2, outer_ix, false);
                    }
                } else {
                    EnvEntry *ixe = env_find_local(global_env, "ix", 2);
                    if (ixe && ixe->borrowed) { ixe->value = make_null(); ixe->borrowed = false; }
                }
                return result;
            }

            bool single = (node->val_name == nullptr);

            LoopFrame frame;
            frame.var_count = single ? 1 : 2;
            frame.vars[0].name = node->key_name;
            frame.vars[0].len  = node->key_len;
            if (!single) {
                frame.vars[1].name = node->val_name;
                frame.vars[1].len  = node->val_len;
            }
            loop_stack_push(frame);

            if (single && node->iterable->type == BINARY && node->iterable->op == TOK_SLICE) {
                AstNode *range = node->iterable;
                Value start_v = eval_expr(range->left);
                Value end_v   = eval_expr(range->right);
                if (start_v.type != ValueType::Int || end_v.type != ValueType::Int) {
                    print_err("for_range");
                    loop_stack_count--;
                    return nullptr;
                }
                Scope scope = scope_open();
                for (long i = start_v.as.i; i <= end_v.as.i; i++) {
                    scope_reset(&scope);
                    env_define(global_env, node->key_name, node->key_len, make_int(i), false);
                    AstNode *signal = exec_stmt(node->body);
                    if (signal) {
                        if (signal->type == BREAK_STMT) break;
                        if (signal->type == CONTINUE_STMT) continue;
                        loop_stack_count--;
                        return signal;
                    }
                }
                loop_stack_count--;
                return nullptr;
            }

            Value iterable = eval_expr(node->iterable);

            if (iterable.type == ValueType::Struct) {
                ObjStruct *s = (ObjStruct*)iterable.as.obj;
                bool mut_st = !s->ns_env && !(node->iterable->type == IDENT && names_struct(node->iterable->name, node->iterable->len));
                const char *vname = single ? node->key_name : node->val_name;
                int vlen = single ? node->key_len : node->val_len;

                AstNode *result = nullptr;
                Scope scope = scope_open();
                for (int i = 0; i < s->count; i++) {
                    scope_reset(&scope);
                    Value *slot = struct_field_slot(iterable, s->fields[i].name, s->fields[i].len);
                    if (!single) {
                        Value key_val = make_str(s->fields[i].name, s->fields[i].len);
                        env_define(global_env, node->key_name, node->key_len, key_val, false);
                    }
                    if (mut_st) {
                        if (env_define(global_env, vname, vlen, make_null(), false)) {
                            EnvEntry *ve = env_find_local(global_env, vname, vlen);
                            ve->value = *slot;
                            ve->borrowed = true;
                        }
                    } else {
                        env_define(global_env, vname, vlen, *slot, false);
                    }
                    AstNode *signal = exec_stmt(node->body);

                    EnvEntry *ve = env_find_local(global_env, vname, vlen);
                    if (mut_st && i < s->count && ve && !ve->borrowed) {
                        Value v = value_copy(ve->value, s->obj.refcount);
                        value_drop(s->fields[i].value);
                        s->fields[i].value = v;
                    }

                    if (signal) {
                        if (signal->type == BREAK_STMT) break;
                        if (signal->type == CONTINUE_STMT) continue;
                        result = signal;
                        break;
                    }
                }
                EnvEntry *ve = env_find_local(global_env, vname, vlen);
                if (ve && ve->borrowed) { ve->value = make_null(); ve->borrowed = false; }
                loop_stack_count--;
                return result;
            }

            if (iterable.type == ValueType::Str || iterable.type == ValueType::Rune) {
                ObjStr *str = (ObjStr*)iterable.as.obj;
                Scope scope = scope_open();
                for (int i = 0; i < str->len; i++) {
                    scope_reset(&scope);
                    Value rune = make_rune(str->chars + i, 1);
                    if (single) {
                        env_define(global_env, node->key_name, node->key_len, rune, false);
                    } else {
                        env_define(global_env, node->key_name, node->key_len, make_int(i), false);
                        env_define(global_env, node->val_name, node->val_len, rune, false);
                    }
                    AstNode *signal = exec_stmt(node->body);
                    if (signal) {
                        if (signal->type == BREAK_STMT) break;
                        if (signal->type == CONTINUE_STMT) continue;
                        loop_stack_count--;
                        return signal;
                    }
                }
                loop_stack_count--;
                return nullptr;
            }

            if (iterable.type != ValueType::Array) {
                print_err("for_in");
                loop_stack_count--;
                return nullptr;
            }

            ObjArray *a = (ObjArray*)iterable.as.obj;
            long seen = 0;
            const char *vname = single ? node->key_name : node->val_name;
            int vlen = single ? node->key_len : node->val_len;

            AstNode *result = nullptr;
            Scope scope = scope_open();
            for (int i = 0; i < a->count; i++) {
                scope_reset(&scope);
                if (!single) {
                    Value key_val = (a->keys[i].type != ValueType::Null) ? a->keys[i] : make_int(seen++);
                    env_define(global_env, node->key_name, node->key_len, key_val, false);
                }
                if (env_define(global_env, vname, vlen, make_null(), false)) {
                    EnvEntry *ve = env_find_local(global_env, vname, vlen);
                    ve->value = a->items[i];
                    ve->borrowed = true;
                }
                AstNode *signal = exec_stmt(node->body);

                EnvEntry *ve = env_find_local(global_env, vname, vlen);
                if (i < a->count && ve && !ve->borrowed) {
                    Value v = value_copy(ve->value, a->obj.refcount);
                    value_drop(a->items[i]);
                    a->items[i] = v;
                }

                if (signal) {
                    if (signal->type == BREAK_STMT) break;
                    if (signal->type == CONTINUE_STMT) continue;
                    result = signal;
                    break;
                }
            }
            EnvEntry *ve = env_find_local(global_env, vname, vlen);
            if (ve && ve->borrowed) { ve->value = make_null(); ve->borrowed = false; }
            loop_stack_count--;
            return result;
        }

        case SWITCH_STMT: {
            Value scrutinee = eval_expr(node->scrutinee);

            EnvEntry *subject = (node->scrutinee->type == IDENT) ? env_find(global_env, node->scrutinee->name, node->scrutinee->len) : nullptr;

            bool guard_ok = true;

            if (node->guard) {
                Value g = eval_expr(node->guard);
                if (g.type != ValueType::Array) {
                    print_err("rhs_in");
                    return nullptr;
                }
                ObjArray *a = (ObjArray*)g.as.obj;
                guard_ok = false;
                for (int i = 0; i < a->count; i++) {
                    Value entry = (a->keys[i].type != ValueType::Null) ? a->keys[i] : a->items[i];
                    if (values_equal(entry, scrutinee)) { guard_ok = true; break; }
                }
            }

            int case_count = node->case_count;
            int default_index = -1;
            int start_index = -1;

            for (int i = 0; i < case_count; i++) {
                AstNode *c = node->cases[i];
                if (c->label->type == DEFAULT_STMT) {
                    default_index = i;
                    continue;
                }
                if (guard_ok && label_matches(c->label, scrutinee, subject ? subject->type_annotation : nullptr)) {
                    start_index = i;
                    break;
                }
            }
            if (start_index == -1) start_index = default_index;
            if (start_index == -1) return nullptr;

            for (int i = start_index; i < case_count; i++) {
                AstNode *c = node->cases[i];
                AstNode *signal = exec_stmt(c->body);
                if (signal && signal->type == FALLTHROUGH_STMT) continue;
                if (signal && signal->type == BREAK_STMT) return nullptr;
                return signal;
            }
            return nullptr;
        }

        case FN_DECL: {
            if (node->is_proctime) return nullptr;

            ObjFn *fn = (ObjFn*)arena_alloc(sizeof(ObjFn));
            fn->obj.type = ValueType::Fn;
            fn->is_native = false;
            fn->obj.refcount = 0;
            fn->decl = node;
            fn->closure = (scope_env && !global_env->caller) ? scope_env : global_env;
            fn->file = current_file;
            fn->source = program_source;
            Value v; v.type = ValueType::Fn; v.as.obj = (Obj*)fn;
            env_define(global_env, node->name, node->len, v, true);
            return nullptr;
        }

        case WORD: {
            return nullptr;
        }

        case METHOD: {
            if (node->is_proctime) return nullptr;
            EnvEntry *existing = env_find_local(global_env, node->name, node->len);
            if (existing) {
                if (find_method(node->name, node->len)) {
                    print_err("duplicate_method", node->len, node->name);
                } else {
                    print_err(node->is_mut ? "mut_redecl" : "immut_redecl", node->len, node->name);
                }
                return nullptr;
            }
            ObjFn *fn = (ObjFn*)arena_alloc(sizeof(ObjFn));
            fn->obj.type = ValueType::Fn;
            fn->obj.refcount = 0;
            fn->is_native = false;
            fn->decl = node;
            fn->closure = (scope_env && !global_env->caller) ? scope_env : global_env;
            fn->file = current_file;
            fn->source = program_source;
            Value v; v.type = ValueType::Fn; v.as.obj = (Obj*)fn;
            env_define(global_env, node->name, node->len, v, !node->is_mut);
            register_method(node->name, node->len);
            return nullptr;
        }

        case STRUCT_DECL: {
            register_struct_decl(node);
            return nullptr;
        }

        case TRY_STMT: {
            if (node->is_proctime) return nullptr;
            Env *saved_env = global_env;
            Env *saved_scope = scope_env;
            int saved_loop_depth = loop_stack_count;
            int errors_before = error_count;
            int env_count_before = global_env->count;
            int defer_count_before = global_env->defer_count;
            const char *saved_file = current_file;
            const char *saved_source = program_source;

            try_depth++;
            bool caught = false;
            AstNode *signal = exec_try_block(node->try_block, &caught);
            try_depth--;

            current_file = saved_file;
            program_source = saved_source;

            if (caught || error_count > errors_before) {
                error_count = errors_before;
                global_env = saved_env;
                scope_env = saved_scope;
                loop_stack_count = saved_loop_depth;
                Value saved_err = last_error_value;
                run_defers(global_env, defer_count_before);
                last_error_value = saved_err;
                if (global_env->count != env_count_before) {
                    global_env->count = env_count_before;
                    if (global_env->hash_slots) env_index_rebuild(global_env);
                }
                env_define(global_env, node->catch_name, node->catch_len, last_error_value, false);
                return exec_stmt(node->catch_block);
            }
            return signal;
        }

        case BREAK_STMT:        return node;
        case CONTINUE_STMT:     return node;
        case FALLTHROUGH_STMT:  return node;

        case RETURN_STMT: {
            AstNode *val = node->value;
            if (val && val->type == ASSIGN) {
                exec_stmt(val);
                return_value = eval_expr(val->target);
            } else {
                return_value = val ? eval_expected(val, return_type_expected) : make_null();
            }
            return node;
        }

        case DEFER_STMT: {
            Env *env = global_env;
            if (env->defer_count == env->defer_capacity) {
                int new_cap = env->defer_capacity < 4 ? 4 : env->defer_capacity * 2;
                AstNode **new_defers = (AstNode**)value_alloc(sizeof(AstNode*) * new_cap);
                Env **new_envs = (Env**)value_alloc(sizeof(Env*) * new_cap);
                for (int i = 0; i < env->defer_count; i++) {
                    new_defers[i] = env->defers[i];
                    new_envs[i] = env->defer_envs[i];
                }
                if (env->defers) pending_push(env->defers, sizeof(AstNode*) * env->defer_capacity, epoch);
                if (env->defer_envs) pending_push(env->defer_envs, sizeof(Env*) * env->defer_capacity, epoch);
                env->defers = new_defers;
                env->defer_envs = new_envs;
                env->defer_capacity = new_cap;
            }
            Env *captured = build_closure_env();
            if (captured == env) {
                captured = nullptr;
            } else {
                captured->refcount++;
            }
            env->defers[env->defer_count] = node->value;
            env->defer_envs[env->defer_count] = captured;
            env->defer_count++;
            return nullptr;
        }

        default:
            print_err("unhandled_node_type", (int)node->type);
            return nullptr;
    }
}

static bool param_is_block(AstNode *param) {
    AstNode *t = param->type_expr;
    return t && t->type == IDENT && t->len == 5 && strncmp(t->name, "block", 5) == 0;
}

static void expand_words(AstNode *program) {
    for (int i = 0; i < program->stmt_count; i++) {
        AstNode *stmt = program->stmts[i];
        if (stmt->type != WORD) continue;
        Value phrase_val;
        if (!env_get(global_env, stmt->name, stmt->len, &phrase_val) || phrase_val.type != ValueType::Fn || ((ObjFn*)phrase_val.as.obj)->is_native) {
            print_err("undefined", stmt->len, stmt->name);
            continue;
        }
        ObjFn *phrase = (ObjFn*)phrase_val.as.obj;
        int pc = phrase->decl->param_count;
        Value *argv = (Value*)arena_alloc(sizeof(Value) * (pc > 0 ? pc : 1));
        int ai = 0;
        for (int pi = 0; pi < pc; pi++) {
            if (param_is_block(phrase->decl->params[pi])) {
                argv[pi] = make_phrase(stmt->block);
            } else {
                argv[pi] = (ai < stmt->arg_count) ? eval_expr(stmt->args[ai++]) : make_null();
            }
        }
        Value result = call_function(phrase, argv, pc, nullptr, stmt->line, stmt->col, nullptr);
        if (result.type == ValueType::Phrase)
            program->stmts[i] = ((ObjPhrase*)result.as.obj)->node;
    }
}

static AstNode* exec_try_block(AstNode *block, bool *caught) {
    jmp_buf *outer = error_handler;
    jmp_buf here;
    error_handler = &here;

    if (setjmp(here) != 0) {
        error_handler = outer;
        *caught = true;
        return nullptr;
    }

    AstNode *signal = exec_stmt(block);
    error_handler = outer;
    return signal;
}

void run_program(AstNode *program, int argc, const char **argv, const char *source) {
    script_argv = argv;
    program_source = source;
    in_exec = true;

    error_handler = &top_handler;
    if (setjmp(top_handler) != 0) exit(top_exit_code);

    for (int i = 0; i < program->stmt_count; i++) {
        exec_stmt(program->stmts[i]);
    }

    Value main_fn;
    if (env_get(global_env, "main", 4, &main_fn) && main_fn.type == ValueType::Fn) {
        ObjArray *argv_arr = (ObjArray*)arena_alloc(sizeof(ObjArray));
        argv_arr->obj.type = ValueType::Array;
        argv_arr->obj.refcount = 0;
        argv_arr->keys = argv_arr->items = {};
        argv_arr->count = argv_arr->capacity = argv_arr->keyed = 0;
        array_needs_capacity(argv_arr, argc);
        argv_arr->count = argc;

        for (int i = 0; i < argc; i++) {
            const char *arg = argv[i];
            const char *eq = (arg[0] == '-' && arg[1] == '-') ? strchr(arg, '=') : nullptr;
            if (eq) {
                int vlen = (int)strlen(eq + 1);
                char *v = (char*)arena_alloc(vlen);
                memcpy(v, eq + 1, vlen);
                argv_arr->keys[i]  = make_null();
                argv_arr->items[i] = make_str(v, vlen);
            } else {
                int len = (int)strlen(arg);
                char *copy = (char*)arena_alloc(len);
                memcpy(copy, arg, len);
                argv_arr->keys[i]  = make_null();
                argv_arr->items[i] = make_str(copy, len);
            }
        }
        Value argv_val; argv_val.type = ValueType::Array; argv_val.as.obj = (Obj*)argv_arr;

        Value main_args[2] = { make_int(argc), argv_val };
        call_function((ObjFn*)main_fn.as.obj, main_args, 2);
    }

    run_defers(global_env);

    if (stdout_open_line) fputc('\n', stdout);
    if (error_count > 0) exit(CODE_ERROR);
}