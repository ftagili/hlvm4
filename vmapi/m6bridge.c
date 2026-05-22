#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define EXPORT __declspec(dllexport)
#else
#include <dlfcn.h>
#include <glob.h>
#include <unistd.h>
#define EXPORT
#endif

#define OUT_BUF 8192
#define ERR_BUF 512

typedef struct MVMInstance MVMInstance;

static char g_last_error[ERR_BUF];
static char g_last_output[OUT_BUF];

static void set_error(const char *message) {
    if (message == NULL) {
        message = "unknown bridge error";
    }
    snprintf(g_last_error, sizeof(g_last_error), "%s", message);
}

static void set_error2(const char *prefix, const char *detail) {
    size_t pos = 0u;
    size_t i = 0u;
    if (detail == NULL) {
        detail = "";
    }
    if (prefix == NULL) {
        prefix = "";
    }
    while (pos + 1u < sizeof(g_last_error) && prefix[i] != '\0') {
        g_last_error[pos++] = prefix[i++];
    }
    i = 0u;
    while (pos + 1u < sizeof(g_last_error) && detail[i] != '\0') {
        g_last_error[pos++] = detail[i++];
    }
    g_last_error[pos] = '\0';
}

#ifndef _WIN32
typedef MVMInstance *(*mvm_create_instance_fn)(void);
typedef void (*mvm_set_clargs_fn)(MVMInstance *, int, char **);
typedef void (*mvm_set_prog_name_fn)(MVMInstance *, const char *);
typedef void (*mvm_set_exec_name_fn)(MVMInstance *, const char *);
typedef void (*mvm_set_lib_path_fn)(MVMInstance *, int, const char **);
typedef void (*mvm_run_file_fn)(MVMInstance *, const char *);
typedef void (*mvm_destroy_instance_fn)(MVMInstance *);

typedef struct {
    void *handle;
    mvm_create_instance_fn create_instance;
    mvm_set_clargs_fn set_clargs;
    mvm_set_prog_name_fn set_prog_name;
    mvm_set_exec_name_fn set_exec_name;
    mvm_set_lib_path_fn set_lib_path;
    mvm_run_file_fn run_file;
    mvm_destroy_instance_fn destroy_instance;
} MoarApi;

static int load_symbol(void *handle, const char *name, void **out) {
    *out = dlsym(handle, name);
    if (*out == NULL) {
        set_error2("missing MoarVM symbol: ", name);
    }
    return *out != NULL;
}

static void *try_dlopen_path(const char *path) {
    void *handle;
    if (path == NULL || path[0] == '\0') {
        return NULL;
    }
    handle = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    if (handle == NULL) {
        set_error2("dlopen failed: ", dlerror());
    }
    return handle;
}

static void *try_dlopen_glob(const char *pattern) {
    glob_t matches;
    void *handle = NULL;
    size_t i;

    memset(&matches, 0, sizeof(matches));
    if (glob(pattern, 0, NULL, &matches) != 0) {
        globfree(&matches);
        return NULL;
    }

    for (i = 0u; i < matches.gl_pathc && handle == NULL; ++i) {
        handle = try_dlopen_path(matches.gl_pathv[i]);
    }

    globfree(&matches);
    return handle;
}

static int load_moar_api(MoarApi *api) {
    static const char *candidates[] = {
        "libmoar.so",
        "libmoar.so.0",
        "/usr/lib/s390x-linux-gnu/libmoar.so",
        "/usr/lib/s390x-linux-gnu/libmoar.so.0",
        "/usr/lib/libmoar.so",
        NULL
    };
    static const char *patterns[] = {
        "/usr/lib/s390x-linux-gnu/libmoar.so*",
        "/usr/lib/*/libmoar.so*",
        "/usr/lib/libmoar.so*",
        "/usr/local/lib/libmoar.so*",
        NULL
    };
    const char *env_path;
    int i;

    memset(api, 0, sizeof(*api));
    set_error("libmoar.so was not found");

    env_path = getenv("M6_LIBMOAR");
    if (env_path != NULL && env_path[0] != '\0') {
        api->handle = try_dlopen_path(env_path);
    }
    for (i = 0; candidates[i] != NULL; ++i) {
        if (api->handle != NULL) {
            break;
        }
        api->handle = try_dlopen_path(candidates[i]);
    }
    for (i = 0; patterns[i] != NULL; ++i) {
        if (api->handle != NULL) {
            break;
        }
        api->handle = try_dlopen_glob(patterns[i]);
    }
    if (api->handle == NULL) {
        return 0;
    }

    return load_symbol(api->handle, "MVM_vm_create_instance", (void **)&api->create_instance) &&
           load_symbol(api->handle, "MVM_vm_set_clargs", (void **)&api->set_clargs) &&
           load_symbol(api->handle, "MVM_vm_set_prog_name", (void **)&api->set_prog_name) &&
           load_symbol(api->handle, "MVM_vm_set_exec_name", (void **)&api->set_exec_name) &&
           load_symbol(api->handle, "MVM_vm_set_lib_path", (void **)&api->set_lib_path) &&
           load_symbol(api->handle, "MVM_vm_run_file", (void **)&api->run_file) &&
           load_symbol(api->handle, "MVM_vm_destroy_instance", (void **)&api->destroy_instance);
}

static long long parse_last_integer_line(const char *text, int *ok_out) {
    long long value = 0;
    int found = 0;
    const char *p = text;

    while (p != NULL && *p != '\0') {
        char *endptr;
        long long candidate;

        while (*p == '\r' || *p == '\n') {
            p++;
        }
        candidate = strtoll(p, &endptr, 10);
        if (endptr != p) {
            while (*endptr != '\0' && isspace((unsigned char)*endptr)) {
                endptr++;
            }
            if (*endptr == '\0' || *endptr == '\n' || *endptr == '\r') {
                value = candidate;
                found = 1;
            }
        }
        p = strchr(p, '\n');
        if (p != NULL) {
            p++;
        }
    }

    if (ok_out != NULL) {
        *ok_out = found;
    }
    return value;
}

typedef struct {
    MoarApi api;
    MVMInstance *instance;
    int ready;
} MoarSession;

static MoarSession g_session;

static int write_all(int fd, const char *text) {
    size_t len;
    size_t done = 0u;
    if (text == NULL) {
        return 1;
    }
    len = strlen(text);
    while (done < len) {
        ssize_t wrote = write(fd, text + done, len - done);
        if (wrote < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 0;
        }
        done += (size_t)wrote;
    }
    return 1;
}

static int ensure_session(void) {
    const char *lib_path[1] = { NULL };

    if (g_session.ready && g_session.instance != NULL) {
        return 1;
    }
    memset(&g_session, 0, sizeof(g_session));
    if (!load_moar_api(&g_session.api)) {
        return 0;
    }
    g_session.instance = g_session.api.create_instance();
    if (g_session.instance == NULL) {
        set_error("MVM_vm_create_instance returned NULL");
        return 0;
    }
    g_session.api.set_clargs(g_session.instance, 0, NULL);
    g_session.api.set_prog_name(g_session.instance, "embedded-bytecode");
    g_session.api.set_exec_name(g_session.instance, "embedded-moar");
    g_session.api.set_lib_path(g_session.instance, 0, lib_path);
    g_session.ready = 1;
    return 1;
}

static long long run_moarvm_file_in_session(const char *bytecode_path, const char *stdin_text,
                                            int *ok_out) {
    char out_template[] = "/tmp/m6bridge-output-XXXXXX";
    char in_template[] = "/tmp/m6bridge-input-XXXXXX";
    int out_fd = -1;
    int in_fd = -1;
    int saved_stdout = -1;
    int saved_stdin = -1;
    ssize_t got;
    int parse_ok = 0;
    long long result = 0;

    if (ok_out != NULL) {
        *ok_out = 0;
    }
    g_last_output[0] = '\0';
    if (bytecode_path == NULL) {
        set_error("bytecode path is NULL");
        return 0;
    }
    if (!ensure_session()) {
        return 0;
    }

    out_fd = mkstemp(out_template);
    if (out_fd < 0) {
        set_error2("mkstemp stdout failed: ", strerror(errno));
        return 0;
    }
    in_fd = mkstemp(in_template);
    if (in_fd < 0) {
        set_error2("mkstemp stdin failed: ", strerror(errno));
        close(out_fd);
        unlink(out_template);
        return 0;
    }
    if (!write_all(in_fd, stdin_text) || lseek(in_fd, 0, SEEK_SET) < 0) {
        set_error2("prepare stdin failed: ", strerror(errno));
        close(in_fd);
        close(out_fd);
        unlink(in_template);
        unlink(out_template);
        return 0;
    }

    saved_stdout = dup(STDOUT_FILENO);
    saved_stdin = dup(STDIN_FILENO);
    if (saved_stdout < 0 || saved_stdin < 0 || dup2(out_fd, STDOUT_FILENO) < 0 ||
        dup2(in_fd, STDIN_FILENO) < 0) {
        set_error2("redirect stdio failed: ", strerror(errno));
        if (saved_stdout >= 0) {
            close(saved_stdout);
        }
        if (saved_stdin >= 0) {
            close(saved_stdin);
        }
        close(in_fd);
        close(out_fd);
        unlink(in_template);
        unlink(out_template);
        return 0;
    }

    g_session.api.set_prog_name(g_session.instance, bytecode_path);
    g_session.api.run_file(g_session.instance, bytecode_path);

    fflush(NULL);
    dup2(saved_stdout, STDOUT_FILENO);
    dup2(saved_stdin, STDIN_FILENO);
    close(saved_stdout);
    close(saved_stdin);
    close(in_fd);
    unlink(in_template);

    if (lseek(out_fd, 0, SEEK_SET) < 0) {
        set_error2("lseek captured output failed: ", strerror(errno));
        close(out_fd);
        unlink(out_template);
        return 0;
    }
    got = read(out_fd, g_last_output, sizeof(g_last_output) - 1u);
    close(out_fd);
    unlink(out_template);
    if (got <= 0) {
        set_error("embedded MoarVM produced no captured stdout");
        return 0;
    }
    g_last_output[got] = '\0';

    result = parse_last_integer_line(g_last_output, &parse_ok);
    if (!parse_ok) {
        set_error2("could not parse integer from MoarVM stdout: ", g_last_output);
    }
    if (ok_out != NULL) {
        *ok_out = parse_ok ? 1 : 0;
    }
    return result;
}
#endif

EXPORT int m6_session_open(const char *bytecode_path) {
#ifdef _WIN32
    (void)bytecode_path;
    set_error2("embedded MoarVM bridge is unavailable on ", "Windows");
    return 0;
#else
    if (bytecode_path == NULL) {
        set_error("bytecode path is NULL");
        return 0;
    }
    return ensure_session();
#endif
}

EXPORT void m6_session_close(void) {
#ifndef _WIN32
    if (g_session.instance != NULL && g_session.api.destroy_instance != NULL) {
        g_session.api.destroy_instance(g_session.instance);
    }
    memset(&g_session, 0, sizeof(g_session));
#endif
}

EXPORT long long m6_session_call_i64(const char *bytecode_path, const char *function_name,
                                     long long arg, int *ok_out) {
#ifdef _WIN32
    (void)bytecode_path;
    (void)function_name;
    (void)arg;
    set_error("embedded MoarVM bridge is available on POSIX builds only");
    if (ok_out != NULL) {
        *ok_out = 0;
    }
    return 0;
#else
    int op = 0;
    char input_buf[128];

    if (function_name == NULL) {
        set_error("function name is NULL");
        if (ok_out != NULL) {
            *ok_out = 0;
        }
        return 0;
    }
    if (strcmp(function_name, "triple_plus_one") == 0) {
        op = 1;
    } else if (strcmp(function_name, "print_int") == 0) {
        op = 2;
    } else {
        set_error2("unknown exported function: ", function_name);
        if (ok_out != NULL) {
            *ok_out = 0;
        }
        return 0;
    }
    snprintf(input_buf, sizeof(input_buf), "%d %lld\n", op, arg);
    return run_moarvm_file_in_session(bytecode_path, input_buf, ok_out);
#endif
}

EXPORT long long m6_run_file(const char *bytecode_path, int *ok_out) {
#ifdef _WIN32
    (void)bytecode_path;
    set_error("embedded MoarVM bridge is available on POSIX builds only");
    if (ok_out != NULL) {
        *ok_out = 0;
    }
    return 0;
#else
    return run_moarvm_file_in_session(bytecode_path, "", ok_out);
#endif
}

EXPORT const char *m6_last_error(void) {
    return g_last_error[0] != '\0' ? g_last_error : "no bridge error recorded";
}

EXPORT const char *m6_last_output(void) {
    return g_last_output;
}

#ifndef _WIN32
typedef struct lua_State lua_State;
typedef long long lua_Integer;
typedef int (*lua_CFunction)(lua_State *L);

extern const char *luaL_checklstring(lua_State *L, int arg, size_t *len);
extern lua_Integer luaL_checkinteger(lua_State *L, int arg);
extern void lua_createtable(lua_State *L, int narr, int nrec);
extern void lua_pushboolean(lua_State *L, int b);
extern void lua_pushcclosure(lua_State *L, lua_CFunction fn, int n);
extern void lua_pushinteger(lua_State *L, lua_Integer n);
extern const char *lua_pushstring(lua_State *L, const char *s);
extern void lua_setfield(lua_State *L, int idx, const char *k);

static int lua_m6_open_session(lua_State *L) {
    const char *path = luaL_checklstring(L, 1, NULL);
    lua_pushboolean(L, m6_session_open(path));
    return 1;
}

static int lua_m6_close_session(lua_State *L) {
    (void)L;
    m6_session_close();
    return 0;
}

static int lua_m6_call_i64(lua_State *L) {
    const char *path = luaL_checklstring(L, 1, NULL);
    const char *name = luaL_checklstring(L, 2, NULL);
    lua_Integer arg = luaL_checkinteger(L, 3);
    int ok = 0;
    long long ret = m6_session_call_i64(path, name, (long long)arg, &ok);
    lua_pushinteger(L, (lua_Integer)ret);
    lua_pushboolean(L, ok);
    lua_pushstring(L, m6_last_output());
    return 3;
}

static int lua_m6_last_error(lua_State *L) {
    lua_pushstring(L, m6_last_error());
    return 1;
}

EXPORT int luaopen_m6bridge(lua_State *L) {
    lua_createtable(L, 0, 5);
    lua_pushcclosure(L, lua_m6_open_session, 0);
    lua_setfield(L, -2, "open_session");
    lua_pushcclosure(L, lua_m6_call_i64, 0);
    lua_setfield(L, -2, "call_i64");
    lua_pushcclosure(L, lua_m6_close_session, 0);
    lua_setfield(L, -2, "close_session");
    lua_pushcclosure(L, lua_m6_last_error, 0);
    lua_setfield(L, -2, "last_error");
    return 1;
}
#endif
