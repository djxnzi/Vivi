void Vivi::processFlags(int argc, char* argv[], std::string& outScriptPath, const char **outScriptArgs, int *outScriptArgCount) {

    outScriptPath.clear();
    *outScriptArgCount = 0;
    bool hasScript = false;
    bool arg1IsPath = false;
    if (argc > 1 && argv[1][0] != '-') {
        outScriptPath = argv[1];
        hasScript = true;
        arg1IsPath = true;
    }

    if (argc == 1) {
        printf("\n");
printf(R"(Welcome to Vivi!

Usage:
    vivi <path>                 Accepts a folder, a *.vivi file, or . for the current directory.
    vivi <path> -lex            Prints out the lexical analysis.
    vivi <path> -ast            Prints out the AST tree.
    vivi -v                     Prints out Vivi's version.
)");
        printf("\n");
    }

    if (hasScript) {
        fs::path p(outScriptPath);
        if (!fs::exists(p)) {
            printf("Error: path '%s' does not exist.\n\n", outScriptPath.c_str());
            hasScript = false;
            outScriptPath.clear();
        } else if (fs::is_directory(p)) {
            fs::path mainPath = p / "main.vivi";
            if (fs::exists(mainPath) && fs::is_regular_file(mainPath)) {
                outScriptPath = mainPath.string();
            } else {
                bool found = false;
                for (const auto& entry : fs::directory_iterator(p)) {
                    if (fs::is_regular_file(entry.status()) && entry.path().extension() == ".vivi") {
                        outScriptPath = entry.path().string();
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    printf("Error: no .vivi file found in directory '%s'.\n\n", p.string().c_str());
                    hasScript = false;
                    outScriptPath.clear();
                }
            }
        } else if (fs::is_regular_file(p)) {
            bool has_shebang = false;
            if (p.extension() != ".vivi") {
                FILE *probe = fopen(p.string().c_str(), "rb");
                if (probe) {
                    has_shebang = (fgetc(probe) == '#' && fgetc(probe) == '!');
                    fclose(probe);
                }
            }
            if (p.extension() != ".vivi" && !has_shebang) {
                printf("Error: '%s' is not a .vivi file.\n\n", outScriptPath.c_str());
                hasScript = false;
                outScriptPath.clear();
            }
        } else {
            printf("Error: '%s' is not a valid file or directory.\n\n", outScriptPath.c_str());
            hasScript = false;
            outScriptPath.clear();
        }
    }

    std::string source;
    if (!outScriptPath.empty()) read_file(outScriptPath.c_str(), source);

    int startIdx = arg1IsPath ? 2 : 1;
    for (int i = startIdx; i < argc; ++i) {
        outScriptArgs[*outScriptArgCount] = argv[i];
        (*outScriptArgCount)++;
        std::string arg(argv[i]);

        auto eqPos = arg.find('=');
        std::string key = (eqPos != std::string::npos) ? arg.substr(0, eqPos) : arg;
        std::string value = (eqPos != std::string::npos) ? arg.substr(eqPos + 1) : "";

        switch (hash(key.c_str())) {
            case hash("-v"):
                printf("Vivi is v%s\n\n", vivi.version);
                break;

            case hash("-lex"): {
                if (!source.empty()) {
                    printf("Lexer output:\n\n");
                    print_lexer(source);
                } else {
                    printf("Error: no source to lex.\n\n");
                }
                outScriptPath.clear();
                break;
            }

            case hash("-ast"): {
                if (!source.empty()) {
                    current_file = outScriptPath.c_str();
                    program_source = source.c_str();
                    Lexer parse_lx = { source.c_str(), source.c_str(), 1, 1 };
                    Parser p = {};
                    p.lx = &parse_lx;
                    p.had_error = false;
                    p.lookahead_count = 0;
                    p.emit_notes = false;
                    parser_advance(&p);

                    find_keywords(source.c_str());
                    AstNode *program = parse_program(&p);
                    if (p.had_error) {
                        printf("\nParsing finished with errors.\n\n");
                    } else {
                        printf("AST output:\n\n");
                        print_ast(program, 0);
                        printf("\n");
                    }
                } else {
                    printf("Error: no source to parse.\n\n");
                }
                outScriptPath.clear();
                break;
            }

            default:
                if (key.size() >= 2 && key[0] == '-' && key[1] == '-') {
                    printf("Unknown flag %s, ignoring.\n\n", argv[i]);
                }
                break;
        }
    }
}

void Vivi::sourceExec(const std::string& source, const std::string& scriptPath, const char * const *scriptArgs, int scriptArgCount) {
    current_file = scriptPath.c_str();
    program_source = source.c_str();
    Lexer parse_lx = { source.c_str(), source.c_str(), 1, 1 };
    Parser p = {};
    p.lx = &parse_lx;
    p.had_error = false;
    p.lookahead_count = 0;
    parser_advance(&p);
    find_keywords(source.c_str());
    AstNode *program = parse_program(&p);

    builtin_env = env_new(nullptr);
    register_builtins(builtin_env);
    global_env = env_new(builtin_env);
    root_env = global_env;

    // autoload _base.vivi
    std::string base_path = lib_dir + "/core/_base.vivi";
    std::string base_source;
    if (read_file(base_path.c_str(), base_source)) {
        char *heap_src = (char*)arena_alloc((int)base_source.length() + 1);
        memcpy(heap_src, base_source.c_str(), base_source.length() + 1);
        char *heap_path = (char*)arena_alloc((int)base_path.length() + 1);
        memcpy(heap_path, base_path.c_str(), base_path.length() + 1);

        const char *saved_file = current_file;
        const char *saved_source = program_source;
        prelude_file = heap_path;
        current_file = heap_path;
        program_source = heap_src;

        Lexer base_lx = { heap_src, heap_src, 1, 1 };
        Parser base_p = {};
        base_p.lx = &base_lx;
        base_p.had_error = false;
        base_p.lookahead_count = 0;
        parser_advance(&base_p);
        AstNode *base_program = parse_program(&base_p);

        if (!base_p.had_error) {
            for (int i = 0; i < base_program->stmt_count; i++)
                exec_stmt(base_program->stmts[i]);
        }

        current_file = saved_file;
        program_source = saved_source;
    }

    const char **argv = (const char**)arena_alloc((scriptArgCount + 1) * sizeof(const char*));
    argv[0] = scriptPath.c_str();
    for (int i = 0; i < scriptArgCount; i++) argv[i + 1] = scriptArgs[i];

    run_proctime(program);
    expand_words(program);
    pt_check_structure(program);

    fwrite(proctime_kept_buf, 1, proctime_kept_size, stdout);
    free(proctime_kept_buf);

    if (pending_errors) {
        fclose(pending_errors);
        fwrite(pending_errors_buf, 1, pending_errors_size, stdout);
        free(pending_errors_buf);
    }

    if (error_count == 0) {
        run_program(program, scriptArgCount + 1, argv, source.c_str());
    } else {
        printf("\n\%d error(s) found; not running.\n\n", error_count);
        exit(CODE_USAGE);
    }
}
void Vivi::seed(unsigned int s) {
    srand(s);
}

void Vivi::restore_tty(bool abnormal) {
    if (!tty_saved) return;

    termios cur;
    bool raw = tcgetattr(0, &cur) == 0 &&
        (cur.c_iflag != startup_tty.c_iflag ||
         cur.c_oflag != startup_tty.c_oflag ||
         cur.c_cflag != startup_tty.c_cflag ||
         cur.c_lflag != startup_tty.c_lflag ||
         cur.c_cc[VMIN] != startup_tty.c_cc[VMIN] ||
         cur.c_cc[VTIME] != startup_tty.c_cc[VTIME]);

    int out = isatty(1) ? 1 : (isatty(2) ? 2 : 0);

    if (raw) {
        static const char full_reset[] =
            "\x1b[?1000l\x1b[?1002l\x1b[?1003l"
            "\x1b[?1006l\x1b[?1015l\x1b[?1016l"
            "\x1b[?1004l\x1b[?2004l\x1b[?2026l"
            "\x1b[?1049l\x1b[?1l\x1b>\x1b[?25h\x1b[0m";
        tcsetattr(0, TCSANOW, &startup_tty);
        tcflush(0, TCIFLUSH);
        write(out, full_reset, sizeof(full_reset) - 1);
    } else if (abnormal) {
        static const char light_reset[] =
            "\x1b[?1000l\x1b[?1002l\x1b[?1003l"
            "\x1b[?1006l\x1b[?1004l\x1b[?25h\x1b[0m";
        write(out, light_reset, sizeof(light_reset) - 1);
    }
}


void Vivi::run(int argc, char* argv[]) {
    seed((unsigned int)time(0));

    if (tcgetattr(0, &startup_tty) == 0) {
        tty_saved = true;
        atexit([] { vivi.restore_tty(); });
        auto on_signal = [](int sig) {
            vivi.restore_tty(true);
            signal(sig, SIG_DFL);
            raise(sig);
        };
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        signal(SIGQUIT, on_signal);
        signal(SIGHUP, on_signal);
    }

    root_dir = fs::canonical("/proc/self/exe").parent_path().string();
    std::string scriptPath;
    const char **scriptArgs = (const char**)arena_alloc(argc * sizeof(const char*));
    int scriptArgCount = 0;
    vivi.processFlags(argc, argv, scriptPath, scriptArgs, &scriptArgCount);

    if (!scriptPath.empty()) {
        std::string source;
        if (!read_file(scriptPath.c_str(), source)) {
            printf("Error: could not open '%s'", scriptPath.c_str());
            return;
        }
        sourceExec(source, scriptPath, scriptArgs, scriptArgCount);
    }
}