static const char* exit_code(int code) {
    switch (code) {
        case CODE_OK:       return "exit code 0: ok";
        case CODE_ERROR:    return "exit code 1: runtime error";
        case CODE_USAGE:    return "exit code 2: parse error";
        case CODE_NOTFOUND: return "exit code 127: not found";
        case CODE_PANIC:    return "exit code 134: abort";
        default:            return "unknown error";
    }
}

static const char* op_symbol(TokenType op) {
    switch (op) {
        case TOK_PLUS:    return "+";
        case TOK_MINUS:   return "-";
        case TOK_STAR:    return "*";
        case TOK_SLASH:   return "/";
        case TOK_PERCENT: return "%%";
        case TOK_CARET:   return "^";
        case TOK_AMP:     return "&";
        case TOK_SHL:     return "<<";
        case TOK_SHR:     return ">>";
        case TOK_LT:      return "<";
        case TOK_LTE:     return "<=";
        case TOK_GT:      return ">";
        case TOK_GTE:     return ">=";
        default:          return "?";
    }
}

static const char* format_op_error(const char *fmt, va_list *args) {
    static char buffer[128];
    TokenType op = (TokenType)va_arg(*args, int);
    snprintf(buffer, sizeof(buffer), fmt, op_symbol(op));
    return buffer;
}

static const char* error_category(const char *code) {
    switch (hash(code)) {
        case hash("not_a_type"):
        case hash("type_mismatch"):
        case hash("param_type_mismatch"):
        case hash("variadic_type_mismatch"):
        case hash("variadic_null"):
        case hash("wrong_return_type"):
        case hash("return_type_mismatch"):
        case hash("coerce"):
        case hash("math_gap"):
        case hash("cast_mismatch"):
        case hash("cast_range"):
        case hash("string_cast"):
            return "Type Mismatch";

        case hash("parse_error"):
        case hash("missing_comma"):
        case hash("malformed_stmt"):
        case hash("local_static_decl"):
        case hash("local_static_fn"):
        case hash("unterminated"):
        case hash("interpolation"):
        case hash("rune_lit"):
            return "Parse Error";

        case hash("missing_arg"):
        case hash("builtin_arity"):
            return "Arity Mismatch";

        case hash("proctime_cycle"):
        case hash("flags_value"):
            return "Proctime Error";

        case hash("cant_destructure"):
        case hash("destructure_val_mismatch"):
            return "Destructure Error";

        case hash("enum_variant"):
        case hash("selector_variant"):
        case hash("selector_ambiguous"):
            return "Enum Error";

        case hash("bad_array_size"):
        case hash("duplicate_struct"):
        case hash("duplicate_method"):
            return "Declaration Error";

        case hash("io_open"):
        case hash("io_read"):
        case hash("io_write"):
        case hash("io_close"):
        case hash("io_run"):
        case hash("io_pipe"):
        case hash("io_wait"):
            return "IO Error";

        default:
            return nullptr;
    }
}

static const char* suggestion_for(const char *code) {
    switch (hash(code)) {
        case hash("immut_redecl"):          return "Use := for mutable.";
        case hash("self_outside_method"):   return "Declare as #method.";
        case hash("no_return_value"):       return "Add a return, or declare as void.";
        case hash("coerce"):                return "use ~ to concatenate strings";
        case hash("local_static_fn"):       return "Use #scope local for module-private functions.";
        default:                            return nullptr;
    }
}

static bool is_internal_error(const char *code) {
    switch (hash(code)) {
        case hash("unhandled"):
        case hash("unhandled_math_op"):
        case hash("unprintable"):
        case hash("unhandled_node_type"):
        case hash("alloc_guard"):
        case hash("non_numeric_range"):
            return true;
        default:
            return false;
    }
}

static bool detect_light_terminal() {
    if (const char *theme = std::getenv("VIVI_THEME")) {
        if (strcmp(theme, "light") == 0) return true;
        if (strcmp(theme, "dark") == 0)  return false;
    }

    if (const char *fgbg = std::getenv("COLORFGBG")) {
        const char *semi = strrchr(fgbg, ';');
        if (semi && semi[1]) {
            int bg = atoi(semi + 1);
            if (bg == 7 || bg == 15) return true;
            if ((bg >= 0 && bg <= 6) || bg == 8) return false;
        }
    }

    if (!isatty(STDIN_FILENO)) return false;
    const char *term = std::getenv("TERM");
    if (!term || strcmp(term, "dumb") == 0 || strcmp(term, "linux") == 0) return false;

    int fd = open("/dev/tty", O_RDWR | O_NOCTTY);
    if (fd < 0) return false;

    termios old_tio, raw_tio;
    if (tcgetattr(fd, &old_tio) != 0) {
        close(fd);
        return false;
    }
    raw_tio = old_tio;
    raw_tio.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    raw_tio.c_cc[VMIN] = 0;
    raw_tio.c_cc[VTIME] = 0;
    tcsetattr(fd, TCSANOW, &raw_tio);

    static const char query[] = "\x1b]11;?\x1b\\";
    bool is_light = false;
    if (write(fd, query, sizeof(query) - 1) > 0) {
        char buf[64];
        int total = 0;
        struct pollfd pfd = { fd, POLLIN, 0 };
        while (total < (int)sizeof(buf) - 1 && poll(&pfd, 1, 35) > 0) {
            ssize_t r = read(fd, buf + total, (size_t)(sizeof(buf) - 1 - total));
            if (r <= 0) break;
            total += (int)r;
            buf[total] = '\0';
            if (strchr(buf, '\x07') || strstr(buf, "\x1b\\")) break;
        }
        buf[total] = '\0';

        const char *rgb = strstr(buf, "rgb:");
        if (rgb) {
            unsigned int r = 0, g = 0, b = 0;
            int r_end = 0, g_end = 0, b_end = 0;
            if (sscanf(rgb + 4, "%x%n/%x%n/%x%n", &r, &r_end, &g, &g_end, &b, &b_end) == 3) {
                auto norm = [](unsigned int v, int digits) -> double {
                    if (digits <= 2) return v / 255.0;
                    if (digits == 3) return v / 4095.0;
                    return v / 65535.0;
                };
                double lum = 0.2126 * norm(r, r_end)
                           + 0.7152 * norm(g, g_end - r_end - 1)
                           + 0.0722 * norm(b, b_end - g_end - 1);
                is_light = (lum >= 0.5);
            }
        }
    }

    tcsetattr(fd, TCSANOW, &old_tio);
    close(fd);
    return is_light;
}

static const CliPalette& cli_palette(FILE *out) {
    static const CliPalette plain = { "", "", "", "", "", "", "", "", "" };
    static const CliPalette dark_tc = {
        "\x1b[0m",
        "\x1b[1m",
        "",
        "\x1b[2m",
        "\x1b[38;2;151;117;166m",
        "\x1b[38;2;151;117;166;1m",
        "\x1b[38;2;47;107;78;1m",
        "\x1b[38;2;220;205;147;1m",
        "\x1b[38;2;113;49;65;1m",
    };
    static const CliPalette light_tc = {
        "\x1b[0m",
        "\x1b[1m",
        "",
        "\x1b[2m",
        "\x1b[38;2;104;71;120m",
        "\x1b[38;2;104;71;120;1m",
        "\x1b[38;2;47;107;78;1m",
        "\x1b[38;2;130;108;40;1m",
        "\x1b[38;2;113;49;65;1m",
    };

    const char *no_color = std::getenv("NO_COLOR");
    if (no_color && no_color[0] != '\0') return plain;

    FILE *tty_stream = (out == pending_errors) ? stderr : out;
    if (!tty_stream) return plain;
    int fd = fileno(tty_stream);
    if (fd < 0 || !isatty(fd)) return plain;

    static int cached_light = -1;
    if (cached_light < 0) cached_light = detect_light_terminal() ? 1 : 0;
    return cached_light ? light_tc : dark_tc;
}

static void print_source_line(FILE *out, const char *src, int target_line, int col, const char *label, int label_len) {
    const CliPalette &cp = cli_palette(out);
    const int context = 2;
    int first = target_line - context;
    if (first < 1) first = 1;
    int last = target_line;
    int w = snprintf(NULL, 0, "%d", last);

    int line = 1;
    const char *p = src;
    while (*p && line < first) {
        if (*p == '\n') line++;
        p++;
    }

    for (; line <= last; line++) {
        if (!*p && line > target_line) break;

        const char *end = p;
        while (*end && *end != '\n') end++;
        int len = (int)(end - p);
        bool is_target = (line == target_line);

        if (len > 0)
            fprintf(out, "  %s%*d%s   %s%.*s%s\n", is_target ? cp.hi : cp.dim, w, line, cp.rst, is_target ? cp.hi : cp.mid, len, p, cp.rst);
        else
            fprintf(out, "  %s%*d%s\n", is_target ? cp.hi : cp.dim, w, line, cp.rst);

        if (is_target) {
            if (col > 0) {
                fprintf(out, "  %*s   ", w, "");
                for (int i = 0; i < col - 1 && i < len; i++) {
                    fputc(p[i] == '\t' ? '\t' : ' ', out);
                }
                fprintf(out, "%sˆ", cp.err);
                if (label) fprintf(out, " %.*s", label_len, label);
                fprintf(out, "%s\n", cp.rst);
            } else if (label) {
                fprintf(out, "  %*s   %s%.*s%s\n", w, "", cp.err, label_len, label, cp.rst);
            }
        }

        if (!*end) break;
        p = end + 1;
    }
}

static void print_breadcrumb(FILE *dest, Env *env) {
    const char *names[64];
    int lens[64];
    int lines[64];
    int count = 0;

    for (Env *e = env; e && e->caller && count < 64; e = e->caller) {
        if (e->call_name) {
            names[count] = e->call_name;
            lens[count] = e->call_name_len;
        } else {
            names[count] = "anon";
            lens[count] = 4;
        }
        lines[count] = e->call_line;
        count++;
    }
    if (count == 0) return;

    const CliPalette &p = cli_palette(dest);
    fprintf(dest, "  %s› ", p.dim);
    for (int i = count - 1; i >= 0; i--) {
        fprintf(dest, "%.*s", lens[i], names[i]);
        if (i > 0) fprintf(dest, "()");
        if (lines[i] > 0) fprintf(dest, ":%d", lines[i]);
        if (i > 0) fprintf(dest, " › ");
    }
    fprintf(dest, "%s\n", p.rst);
}

static bool prev_was_oneline = false;

static void write_error(FILE *dest, const char *msg, int n, const char *code, const char *hint) {
    const char *category = error_category(code);
    bool internal = is_internal_error(code);
    const char *file = current_file;
    const char *src = program_source;
    int line = current_line, col = current_col;
    Env *env = global_env;

    while (prelude_file && file == prelude_file && env && env->caller && env->call_file) {
        file = env->call_file;
        src = env->call_source;
        line = env->call_line;
        col = env->call_col;
        env = env->caller;
    }
    if (!file) file = "<unknown>";

    const CliPalette &p = cli_palette(dest);

    if (category && src) {
        // Expanded error
        if (prev_was_oneline) fputc('\n', dest);
        prev_was_oneline = false;
        if (col > 0)
            fprintf(dest, "%s×%s %s%s%s  %s%s :: %d:%d%s\n", p.err, p.rst, p.hi, category, p.rst, p.dim, file, line, col, p.rst);
        else
            fprintf(dest, "%s×%s %s%s%s  %s%s :: %d%s\n", p.err, p.rst, p.hi, category, p.rst, p.dim, file, line, p.rst);
        fprintf(dest, "%s━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━%s\n", p.dim, p.rst);
        print_source_line(dest, src, line, col, msg, n);
        if (hint) fprintf(dest, "\n  %s†%s %stry:%s %s%s%s\n", p.acc, p.rst, p.hi, p.rst, p.mid, hint, p.rst);
        print_breadcrumb(dest, env);
        fputc('\n', dest);
    } else if (internal) {
        prev_was_oneline = true;
        fprintf(dest, "%s×%s %s%s :: %d%s  %s[internal]%s %.*s\n", p.err, p.rst, p.hi, file, line, p.rst, p.dim, p.rst, n, msg);
    } else {
        // One line error
        prev_was_oneline = true;
        fprintf(dest, "%s×%s %s%s :: %d%s  %.*s\n", p.err, p.rst, p.hi, file, line, p.rst, n, msg);
        if (hint) fprintf(dest, "  %s†%s %stry:%s %s%s%s\n", p.acc, p.rst, p.hi, p.rst, p.mid, hint, p.rst);
    }
}

static void build_caught_string(const char *heap, int n) {
    const char *file = current_file;
    int line = current_line, col = current_col;
    Env *env = global_env;

    while (prelude_file && file == prelude_file && env && env->caller && env->call_file) {
        file = env->call_file;
        line = env->call_line;
        col = env->call_col;
        env = env->caller;
    }

    char *caught_buf = nullptr;
    size_t caught_size = 0;
    FILE *caught_stream = open_memstream(&caught_buf, &caught_size);
    fprintf(caught_stream, "[CAUGHT] ");
    fwrite(heap, 1, (size_t)n, caught_stream);
    if (file) {
        fprintf(caught_stream, " in %s:%d:%d", file, line, col);
    }
    print_breadcrumb(caught_stream, env);
    fclose(caught_stream);
    last_error_value = make_str(caught_buf, (int)caught_size);
}

static const char* value_type_label(ValueType t) {
    switch (t) {
        case ValueType::Null:   return "null";
        case ValueType::Bool:   return "bool";
        case ValueType::Int:    return "int";
        case ValueType::Float:  return "float";
        case ValueType::Str:    return "string";
        case ValueType::Rune:   return "rune";
        case ValueType::Array:  return "array";
        case ValueType::Struct: return "struct";
        case ValueType::Fn:     return "function";
        default:                return "value";
    }
}

static void type_annotation_name(AstNode *t, const char **name, int *len) {
    static char buf[64];
    if (t && t->type == IDENT && t->name) { *name = t->name; *len = t->len; }
    else if (t && t->type == ARRAY_TYPE && t->element_type && t->element_type->type == IDENT) {
        *len = snprintf(buf, sizeof(buf), "%.*s[]", t->element_type->len, t->element_type->name);
        *name = buf;
    }
    else { *name = "the declared type"; *len = 17; }
}

static void err_type_mismatch(AstNode *annotation, Value v) {
    const char *tn;
    int tl;
    type_annotation_name(annotation, &tn, &tl);
    print_err("type_mismatch", tl, tn, value_type_label(v.type));
}

static bool is_scalar_type(const char *name, int len) {
    static const char *scalars[] = {
        "string", "rune", "bool", "i8", "i16", "i32", "i64",
        "u8", "u16", "u32", "u64", "f32", "f64",
    };
    for (const char *s : scalars)
        if ((int)strlen(s) == len && strncmp(s, name, len) == 0) return true;
    return false;
}

static int edit_distance(const char *a, int al, const char *b, int bl) {
    if (al > 31 || bl > 31) return 99;
    int prev[32], cur[32];
    for (int j = 0; j <= bl; j++) prev[j] = j;
    for (int i = 1; i <= al; i++) {
        cur[0] = i;
        for (int j = 1; j <= bl; j++) {
            int best = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            if (prev[j] + 1 < best) best = prev[j] + 1;
            if (cur[j - 1] + 1 < best) best = cur[j - 1] + 1;
            cur[j] = best;
        }
        memcpy(prev, cur, sizeof(int) * (size_t)(bl + 1));
    }
    return prev[bl];
}

static void closest_in_env(Env *env, const char *name, int len, int *best, const char **out, int *out_len) {
    for (Env *e = env; e; e = e->parent) {
        for (int i = 0; i < e->count; i++) {
            EnvEntry *en = &e->entries[i];
            if (en->len > 0 && en->name[0] == '_') continue;
            if (en->len == len && strncmp(en->name, name, len) == 0) continue;
            int d = edit_distance(name, len, en->name, en->len);
            if (d < *best) { *best = d; *out = en->name; *out_len = en->len; }
        }
    }
}

static bool closest_name(const char *name, int len, const char **out, int *out_len) {
    if (len < 3) return false;
    int limit = len / 3;
    if (limit < 1) limit = 1;
    int best = limit + 1;

    closest_in_env(global_env, name, len, &best, out, out_len);
    closest_in_env(pt_check_env, name, len, &best, out, out_len);
    closest_in_env(pt_bleed_env, name, len, &best, out, out_len);
    return best <= limit;
}

static const char* build_hint(const char *code, va_list args, char *buf, size_t size) {
    switch (hash(code)) {
        case hash("undefined"): {
            int len = va_arg(args, int);
            const char *name = va_arg(args, const char*);
            const char *near_name = nullptr;
            int near_len = 0;
            if (!closest_name(name, len, &near_name, &near_len)) return nullptr;
            snprintf(buf, size, "Did you mean '%.*s'?", near_len, near_name);
            return buf;
        }
        case hash("type_mismatch"): {
            int tl = va_arg(args, int);
            const char *tn = va_arg(args, const char*);
            const char *got = va_arg(args, const char*);
            if (!is_scalar_type(tn, tl)) return nullptr;
            bool got_is_type = !strcmp(got, "string") || !strcmp(got, "rune") || !strcmp(got, "bool");
            bool got_castable = got_is_type || !strcmp(got, "int") || !strcmp(got, "float");
            if (!got_castable) return nullptr;
            if (got_is_type)
                snprintf(buf, size, "%.*s(...) to cast, or declare it as %s", tl, tn, got);
            else
                snprintf(buf, size, "%.*s(...) to cast", tl, tn);
            return buf;
        }
        default:
            return suggestion_for(code);
    }
}

static void print_traceback(int err_line, int err_col, FILE *dest) {
    const char *file = current_file ? current_file : "<unknown>";
    if (!program_source) {
        fprintf(dest, "%s:%d:%d", file, err_line, err_col);
        return;
    }
    fprintf(dest, "%s:%d:%d\n", file, err_line, err_col);
    print_source_line(dest, program_source, err_line, err_col, nullptr, 0);
    print_breadcrumb(dest, global_env);
}

void print_err(const char* code, ...) {
    const char* fmt;
    va_list args, probe;
    va_start(args, code);
    va_copy(probe, args);

    switch (hash(code)) {
        // Lexer / parser
        case hash("unterminated"):              fmt = "Unterminated string literal starting at line %d"; break;
        case hash("interpolation"):             fmt = "Invalid expression inside string interpolation"; break;
        case hash("rune_lit"):                  fmt = "Rune literal must be exactly one character, got %d at line %d"; break;
        case hash("parse_error"):               fmt = "%s (got '%.*s')"; break;
        case hash("missing_comma"):             fmt = "expected ',' between arguments"; break;
        case hash("local_static_decl"):         fmt = "local/static must prefix a declaration (got '%.*s')"; break;
        case hash("local_static_fn"):           fmt = "'%s' cannot be applied to function declarations."; break;

        // Proctime
        case hash("proctime_cycle"):            fmt = "Circular proctime dependency involving '%.*s'"; break;
        case hash("flags_value"):               fmt = "You asked the compiler to add enum #flags to '%.*s'. Remove the #flags directive if you want to unga bunga bit shift yourself."; break;

        // Declarations / variables / types
        case hash("undefined"):                 fmt = "'%.*s' is not declared."; break;
        case hash("immut_redecl"):              fmt = "Can't redeclare '%.*s'. Declared with ::."; break;
        case hash("mut_redecl"):                fmt = "Can't redeclare '%.*s'."; break;
        case hash("reserved"):                  fmt = "'%.*s' collides with a builtin function."; break;
        case hash("reserved_type"):             fmt = "Type name can't be used as a declaration name (got '%.*s')."; break;
        case hash("type_mismatch"):             fmt = "expected %.*s, got %s"; break;
        case hash("not_a_type"):                fmt = "'%.*s' is not a type."; break;
        case hash("bad_array_size"):            fmt = "Array size for '%.*s' must be a non-negative integer."; break;
        case hash("ident_assignment"):          fmt = "Can only assign to a plain identifier or struct field."; break;
        case hash("param_null"):                fmt = "Parameter '%.*s' is typed and cannot be null."; break;
        case hash("void_decl"):                 fmt = "'void' cannot be used as a variable type."; break;

        // Control flow
        case hash("for_range"):                 fmt = "For loop range bounds must be integers."; break;
        case hash("for_in"):                    fmt = "For in requires an array, struct, string or enum."; break;
        case hash("non_numeric_range"):         fmt = "Switch range case only supports numbers, lang gap needs fixing."; break;

        // Operators / expressions
        case hash("unary"):                     fmt = "Unary '-' only supports numbers."; break;
        case hash("postfix"):                   fmt = "'++'/'--' only supports plain identifiers."; break;
        case hash("deref_type"):                fmt = "Dereference target must be a pointer."; break;
        case hash("unhandled"):                 fmt = "Unhandled unary op %d."; break;
        case hash("unhandled_math_op"):         fmt = "Unhandled math op %d."; break;
        case hash("bitwise_int_only"):          fmt = "Bitwise operators only support integers."; break;
        case hash("only_num"):                  fmt = "Operator %d only supports numbers."; break;
        case hash("coerce"):                    fmt = "Can't coerce non-numeric string for arithmetic."; break;
        case hash("rhs_in"):                    fmt = "'in' requires an array on the right."; break;
        case hash("math_gap"):                  fmt = format_op_error("Operator '%s' does not support this operand type.", &args); break;
        case hash("unprintable"):               fmt = "Unprintable value type %d."; break;

        // Typecasts
        case hash("cast_mismatch"):             fmt = "Cannot cast this value to %.*s."; break;
        case hash("string_cast"):               fmt = "Cannot cast this value to a string."; break;
        case hash("cast_range"):                fmt = "Value doesn't fit in %.*s."; break;

        // Functions / calls
        case hash("not_function"):              fmt = "'%.*s' is not a function."; break;
        case hash("not_method"):                fmt = "'%.*s' is not a method."; break;
        case hash("not_callable"):              fmt = "Value is not callable."; break;
        case hash("missing_arg"):               fmt = "Missing argument for parameter '%.*s'."; break;
        case hash("param_type_mismatch"):       fmt = "Argument for parameter '%.*s' does not match declared type (expected %.*s, got %s)."; break;
        case hash("variadic_type_mismatch"):    fmt = "Variadic argument %d does not match declared type (expected %.*s, got %s)."; break;
        case hash("variadic_null"):             fmt = "Variadic argument %d is typed and cannot be null."; break;
        case hash("no_return_value"):           fmt = "Function declared with '-> type' must return a value."; break;
        case hash("wrong_return_type"):         fmt = "Return value doesn't match declared return type '%.*s'."; break;
        case hash("return_type_mismatch"):      fmt = "Return value doesn't match declared return type."; break;
        case hash("self_outside_method"):       fmt = "'self' used outside a method."; break;

        // Structs / fields
        case hash("field_access"):              fmt = "'.' only works on structs."; break;
        case hash("field_assignment"):          fmt = "Field assignment only works on structs."; break;
        case hash("no_field"):                  fmt = "No such field '%.*s'."; break;
        case hash("no_field_access"):           fmt = "Field access not supported for this type."; break;
        case hash("duplicate_struct"):          fmt = "Struct '%.*s' is already declared."; break;
        case hash("cant_destructure"):          fmt = "Cannot destructure this value, expected an array or struct."; break;
        case hash("destructure_val_mismatch"):  fmt = "Destructuring expected %d values, got %d."; break;

        // Enums
        case hash("enum_variant"):              fmt = "Enum variant '%.*s' has no value and the previous variant isn't numeric."; break;
        case hash("selector_variant"):          fmt = "'.%.*s' has no expected struct type, and no declared struct has that field."; break;
        case hash("selector_ambiguous"):        fmt = "'.%.*s' has no expected struct type, and more than one declared struct has that field."; break;

        // Arrays / indexing
        case hash("arr_index"):                 fmt = "Indexing only works on arrays."; break;
        case hash("int_or_str"):                fmt = "Array index must be int or string."; break;
        case hash("index_not_found"):           fmt = "Index not found."; break;
        case hash("pop_empty"):                 fmt = "pop() called on an empty array."; break;
        case hash("take_out_of_range"):         fmt = "take() index out of range."; break;
        case hash("sort_non_numeric"):          fmt = "sort() only works on arrays of numbers."; break;
        case hash("cant_sort"):                 fmt = "sort() can't order null, bool, array, struct or function values."; break;

        // String / array methods
        case hash("char_at_pos"):               fmt = "char_at() position must be an integer."; break;
        case hash("char_at_range"):             fmt = "char_at() index out of range."; break;
        case hash("method_wrong_args"):         fmt = "'%.*s' called with the wrong number of arguments."; break;
        case hash("method_wrong_type"):         fmt = "Method '%.*s' is not supported on this type."; break;
        case hash("unknown_method"):            fmt = "Unknown array method '%.*s'."; break;

        // Builtins
        case hash("print_wrong_args"):          fmt = "print() takes exactly one argument."; break;
        case hash("print_no_args"):             fmt = "print() was not provided with a string."; break;
        case hash("exit_not_int"):              fmt = "Exit code must be an integer."; break;
        case hash("ext_not_str"):               fmt = "Ext path must be a string."; break;

        // Directives
        case hash("cant_find_import"):          fmt = "Cannot find import '%s'."; break;
        case hash("import_parse_err"):          fmt = "Parse error in import '%s'."; break;
        case hash("duplicate_method"):          fmt = "Method '%.*s' is already declared."; break;
        case hash("not_a_method"):              fmt = "'%.*s' is not a method."; break;

        // Builtins
        case hash("builtin_arity"):             fmt = "Builtin '%.*s' expects %d argument(s), got %d."; break;
        case hash("builtin_contract"):          fmt = "Builtin '%.*s' received an invalid argument."; break;
        case hash("io_open"):                   fmt = "Could not open '%.*s': %s."; break;
        case hash("io_read"):                   fmt = "Could not read fd %d: %s."; break;
        case hash("io_write"):                  fmt = "Could not write fd %d: %s."; break;
        case hash("io_close"):                  fmt = "Could not close fd %d: %s."; break;
        case hash("io_run"):                    fmt = "Could not run '%.*s': %s."; break;
        case hash("io_pipe"):                   fmt = "Could not create a pipe: %s."; break;
        case hash("io_wait"):                   fmt = "Could not wait for process %d: %s."; break;

        // General / runtime infra
        case hash("runtime_error"):             fmt = "Runtime error '%.*s'."; break;
        case hash("unhandled_node_type"):       fmt = "Unhandled node type %d."; break;
        case hash("alloc_guard"):               fmt = "Allocation guard: single request of %zu bytes exceeds the %zu byte allocation limit."; break;
        case hash("malformed_stmt"):            fmt = "%s"; break;

        default:                                fmt = "Unknown error code"; break;
    }

    char hint_buf[160];
    const char *hint = build_hint(code, probe, hint_buf, sizeof(hint_buf));
    va_end(probe);

    char buf[512];
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    if (n < 0) n = 0;
    if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;

    char *heap = (char*)arena_alloc(n);
    memcpy(heap, buf, n);
    bool will_exit = in_exec && try_depth == 0;

    if (in_exec) {
        build_caught_string(heap, n);

        if (will_exit) {
            if (stdout_open_line) fputc('\n', stdout);
            fflush(stdout);
            vivi.restore_tty(true);
            write_error(stderr, heap, n, code, hint);
        }

        error_count++;
        if (will_exit) exit(CODE_ERROR);
        longjmp(*error_handler, 1);
    }

    if (!pending_errors) pending_errors = open_memstream(&pending_errors_buf, &pending_errors_size);

    build_caught_string(heap, n);

    if (try_depth == 0) {
        FILE *dest = !program_output ? stderr : pending_errors;
        write_error(dest, heap, n, code, hint);
    }

    error_count++;
}
