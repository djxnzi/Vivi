static Token peek_at(Parser *p, int n) {
    while (p->lookahead_count < n) {
        p->lookahead[p->lookahead_count++] = next_token(p->lx);
    }
    return p->lookahead[n - 1];
}

static void parser_advance(Parser *p) {
    p->previous = p->current;
    if (p->lookahead_count > 0) {
        p->current = p->lookahead[0];
        for (int i = 1; i < p->lookahead_count; i++) p->lookahead[i - 1] = p->lookahead[i];
        p->lookahead_count--;
    } else {
        p->current = next_token(p->lx);
    }
}

static bool check(Parser *p, TokenType type) {
    return p->current.type == type;
}

static bool match(Parser *p, TokenType type) {
    if (!check(p, type)) return false;
    parser_advance(p);
    return true;
}

static void set_error_anchor(Parser *p) {
    if (p->previous.len > 0 && p->current.line > p->previous.line) {
        current_line = p->previous.line;
        current_col = p->previous.col + p->previous.len;
    } else {
        current_line = p->current.line;
        current_col = p->current.col;
    }
}

static void parser_error(Parser *p, const char *msg) {
    p->had_error = true;
    set_error_anchor(p);
    print_err("parse_error", msg, p->current.len, p->current.start);
}

static void expect(Parser *p, TokenType type, const char *msg) {
    if (check(p, type)) { parser_advance(p); return; }
    set_error_anchor(p);
    print_err("malformed_stmt", msg);
    parser_advance(p);
}

static Precedence binary_precedence(TokenType type) {
    switch (type) {
        case TOK_OR:            return PREC_OR;
        case TOK_AND:           return PREC_AND;
        case TOK_EQ:
        case TOK_NEQ:
        case TOK_IN:
                                return PREC_EQUALITY;
        case TOK_LT:
        case TOK_LTE:
        case TOK_GT:
        case TOK_GTE:
                                return PREC_COMPARISON;
        case TOK_TILDE:         return PREC_CONCAT;
        case TOK_SLICE:         return PREC_SLICE;
        case TOK_PLUS:
        case TOK_MINUS:
                                return PREC_ADDITIVE;
        case TOK_STAR:
        case TOK_SLASH:
        case TOK_PERCENT:
                                return PREC_MULTIPLICATIVE;
        case TOK_AMP:
        case TOK_CARET:
                                return PREC_BITWISE;
        case TOK_SHL:
        case TOK_SHR:
                                return PREC_SHIFT;
        default:                return PREC_NONE;
    }
}

static bool is_binary_op(TokenType type) {
    return binary_precedence(type) != PREC_NONE;
}

static bool is_assign_op(TokenType type) {
    switch (type) {
        case TOK_ASSIGN:
        case TOK_PLUSEQ: case TOK_MINUSEQ:
        case TOK_STAREQ: case TOK_SLASHEQ:
        case TOK_MODEQ:  case TOK_TILDEEQ:
            return true;
        default:
            return false;
    }
}

static bool is_type_keyword(TokenType type) {
    switch (type) {
        case TOK_TYPE_RUNE: case TOK_TYPE_STR: case TOK_TYPE_BOOL:
        case TOK_TYPE_I8: case TOK_TYPE_I16: case TOK_TYPE_I32: case TOK_TYPE_I64:
        case TOK_TYPE_U8: case TOK_TYPE_U16: case TOK_TYPE_U32: case TOK_TYPE_U64:
        case TOK_TYPE_F32: case TOK_TYPE_F64: case TOK_TYPE_EXT:
            return true;
        default:
            return false;
    }
}

static bool is_type_name_token(Token t) {
    if (t.type != TOK_IDENT) return false;
    ValueType vt;
    return ident_is_type_name(t.start, t.len, &vt);
}

static bool at_type_annotation(Parser *p) {
    if (is_type_keyword(p->current.type) || check(p, TOK_ENUM) || check(p, TOK_STRUCT)) return true;
    if (check(p, TOK_IDENT)) {
        TokenType next = peek_at(p, 1).type;
        if (next == TOK_IDENT || next == TOK_ELLIPSES) return true;
        if (next == TOK_LBRACKET && peek_at(p, 2).type == TOK_RBRACKET) return true;
    }
    if (is_type_name_token(p->current)) {
        TokenType next = peek_at(p, 1).type;
        if (next == TOK_LBRACKET || next == TOK_STAR) return true;
    }
    return false;
}

static bool is_type_void(Token t) {
    return t.type == TOK_IDENT && t.len == 4 && strncmp(t.start, "void", 4) == 0;
}

static bool check_fn(Parser *p) {
    Lexer tmp = *p->lx;
    tmp.cur = p->current.start;
    tmp.line = p->current.line;
    tmp.col = p->current.col;
    int d = 0;
    Token t = next_token(&tmp);

    if (t.type == TOK_LBRACKET) {
        do { if (t.type == TOK_LBRACKET) d++; else if (t.type == TOK_RBRACKET) d--;
             t = next_token(&tmp); } while (d > 0 && t.type != TOK_EOF);
    } else if (is_type_keyword(t.type) || is_type_name_token(t) || is_type_void(t) || t.type == TOK_STRUCT) {
        t = next_token(&tmp);
        if (t.type == TOK_STAR) t = next_token(&tmp);
        else if (t.type == TOK_LBRACKET) { t = next_token(&tmp);
            if (t.type == TOK_RBRACKET) t = next_token(&tmp); }
    }
    if (t.type == TOK_IDENT) {
        if (is_keyword(t.start, t.len)) return false;
        Lexer after = tmp;
        Token n1 = next_token(&after);
        if (n1.type == TOK_LPAREN) {
            t = next_token(&tmp);
        } else if (n1.type == TOK_LBRACKET && next_token(&after).type == TOK_RBRACKET) {
            next_token(&tmp);
            next_token(&tmp);
            t = next_token(&tmp);
            if (t.type == TOK_IDENT) {
                t = next_token(&tmp);
                if (t.type != TOK_IMMUT && t.type != TOK_MUT) return false;
                t = next_token(&tmp);
            }
        } else {
            if (n1.type == TOK_IDENT) t = next_token(&tmp);
            t = next_token(&tmp);
            if (t.type != TOK_IMMUT && t.type != TOK_MUT) return false;
            t = next_token(&tmp);
        }
    }
    if (t.type != TOK_LPAREN || t.line != p->current.line) return false;

    d = 0;
    do { if (t.type == TOK_LPAREN) d++; else if (t.type == TOK_RPAREN) d--;
         t = next_token(&tmp); } while (d > 0 && t.type != TOK_EOF);
    return t.type == TOK_LBRACE;
}

static bool starts_expression(TokenType type) {
    switch (type) {
        // Bunch of token checks to check if we're dereferencing or multiplying
        case TOK_NOT: case TOK_MINUS:
        case TOK_AMP: case TOK_INT_LIT:
        case TOK_FLOAT_LIT: case TOK_STR_LIT:
        case TOK_RUNE_LIT: case TOK_TRUE:
        case TOK_FALSE: case TOK_NULL:
        case TOK_IDENT:
        case TOK_LPAREN: case TOK_LBRACKET:
        case TOK_LBRACE: case TOK_IF:
            return true;
        default:
            return is_type_keyword(type);
    }
}

static bool has_closing_paren(Parser *p) {
    int parens = 1;
    int braces = 0;

    auto step = [&](TokenType t) -> int {
        if (t == TOK_LPAREN) parens++;
        else if (t == TOK_RPAREN) {
            if (--parens == 0) return 1;
        } else if (t == TOK_LBRACE) braces++;
        else if (t == TOK_RBRACE) {
            if (braces == 0) return -1;
            braces--;
        } else if (t == TOK_EOF) return -1;
        else if (parens == 1 && braces == 0
                 && (t == TOK_MUT || t == TOK_IMMUT || t == TOK_SEMICOLON)) return -1;
        return 0;
    };

    if (int r = step(p->current.type)) return r > 0;
    for (int i = 0; i < p->lookahead_count; i++) {
        if (int r = step(p->lookahead[i].type)) return r > 0;
    }

    for (const char *c = p->lx->cur; *c; c++) {
        if (*c == '"' || *c == '\'') {
            char q = *c++;
            while (*c && *c != q) {
                if (*c == '\\' && c[1]) c++;
                c++;
            }
            if (!*c) return false;
            continue;
        }
        if ((*c == '/' && c[1] == '/') || (*c == ';' && c[1] == ';')) {
            while (*c && *c != '\n') c++;
            if (!*c) return false;
            continue;
        }
        if (*c == '/' && c[1] == '*') {
            c += 2;
            while (*c && !(*c == '*' && c[1] == '/')) c++;
            if (!*c) return false;
            c++;
            continue;
        }

        if (*c == '(') parens++;
        else if (*c == ')') {
            if (--parens == 0) return true;
        } else if (*c == '{') braces++;
        else if (*c == '}') {
            if (braces == 0) return false;
            braces--;
        } else if (parens == 1 && braces == 0) {
            if (*c == ';' || (*c == ':' && (c[1] == '=' || c[1] == ':'))) return false;
        }
    }
    return false;
}

static void sync(Parser *p) {
    while (!check(p, TOK_EOF)) {
        if (p->current.preceded_nl) return;
        if (check(p, TOK_SEMICOLON)) { parser_advance(p); return; }
        if (check(p, TOK_RBRACE)) return;
        parser_advance(p);
    }
}