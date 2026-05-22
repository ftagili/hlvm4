local function ensure_output_dir()
  local sep = package.config:sub(1, 1)
  if sep == "\\" then
    os.execute("if not exist output mkdir output >NUL 2>NUL")
  else
    os.execute("mkdir -p output >/dev/null 2>&1")
  end
end

local function is_windows()
  return package.config:sub(1, 1) == "\\"
end

local function shell_quote(text)
  local s = tostring(text or "")
  if is_windows() then
    return '"' .. s:gsub('"', '\\"') .. '"'
  end
  s = s:gsub("\\", "\\\\")
       :gsub('"', '\\"')
       :gsub("%$", "\\$")
       :gsub("`", "\\`")
  return '"' .. s .. '"'
end

local function run_command(command)
  local ok, how, code = os.execute(command)
  if ok == true or ok == 0 then
    return true
  end
  if type(ok) == "number" then
    if ok == 0 then
      return true
    end
    return nil, string.format("command failed with code %s: %s", tostring(ok), command)
  end
  return nil, string.format("command failed (%s/%s): %s", tostring(how), tostring(code), command)
end

local function read_text_file(path)
  local f, err = io.open(path, "rb")
  if not f then
    return nil, err
  end
  local data = f:read("*a")
  f:close()
  return data
end

local function write_text_file(path, text)
  local f, err = io.open(path, "wb")
  if not f then
    return nil, err
  end
  f:write(text)
  f:close()
  return true
end

local function looks_like_bytecode_path(path)
  return type(path) == "string" and path:match("%.moarvm$") ~= nil
end

local function build_bytecode(n, vm_tool, bytecode_path)
  local template_path = "templates/math_program.src.in"
  local src_path = string.format("output/generated_%d.src", n)
  local nqp_path = string.format("output/generated_%d.nqp", n)
  local json_path = string.format("output/generated_%d.json", n)
  local nqp_bin = os.getenv("NQP") or "nqp"
  local template, read_err = read_text_file(template_path)

  if not template then
    return nil, "cannot read " .. template_path .. ": " .. tostring(read_err)
  end
  local ok_write, write_err = write_text_file(src_path, template:gsub("{{N}}", tostring(n)))
  if not ok_write then
    return nil, "cannot write generated source: " .. tostring(write_err)
  end

  local emit_cmd = string.format(
    "%s emit-nqp %s %s --json %s",
    shell_quote(vm_tool),
    shell_quote(src_path),
    shell_quote(nqp_path),
    shell_quote(json_path)
  )
  local ok_emit, emit_err = run_command(emit_cmd)
  if not ok_emit then
    return nil, emit_err
  end

  local nqp_cmd = string.format(
    "%s --setting=NULL --no-regex-lib --target=mbc --output=%s %s",
    shell_quote(nqp_bin),
    shell_quote(bytecode_path),
    shell_quote(nqp_path)
  )
  local ok_nqp, nqp_err = run_command(nqp_cmd)
  if not ok_nqp then
    return nil, nqp_err
  end

  return bytecode_path
end

local function load_bridge()
  package.cpath = "./vmapi/?.so;./vmapi/lib?.so;" .. package.cpath

  local ok_mod, bridge = pcall(require, "m6bridge")
  if ok_mod and bridge then
    return {
      open = function(bytecode_path)
        return bridge.open_session(bytecode_path)
      end,
      call = function(bytecode_path, name, value)
        local ret, ok, captured = bridge.call_i64(bytecode_path, name, value)
        if not ok then
          local detail = bridge.last_error and bridge.last_error() or "no detail"
          return nil, "embedded MoarVM call failed: " .. detail
        end
        return ret, captured or ""
      end,
      close = function()
        bridge.close_session()
      end,
    }
  end

  local ok_ffi, ffi = pcall(require, "ffi")
  if ok_ffi then
    ffi.cdef[[
      int m6_session_open(const char *bytecode_path);
      void m6_session_close(void);
      long long m6_session_call_i64(const char *bytecode_path, const char *function_name,
                                    long long arg, int *ok_out);
      const char *m6_last_error(void);
      const char *m6_last_output(void);
    ]]
    local candidates = {
      "./vmapi/libm6bridge.so",
      "./vmapi/libm6bridge.dylib",
      "./vmapi/m6bridge.dll",
    }
    for _, path in ipairs(candidates) do
      local loaded, lib = pcall(ffi.load, path)
      if loaded then
        return {
          open = function(bytecode_path)
            return lib.m6_session_open(bytecode_path) ~= 0
          end,
          call = function(bytecode_path, name, value)
            local ok = ffi.new("int[1]", 0)
            local ret = lib.m6_session_call_i64(bytecode_path, name, value, ok)
            if ok[0] == 0 then
              return nil, "embedded MoarVM call failed: " .. ffi.string(lib.m6_last_error())
            end
            return tonumber(ret), ffi.string(lib.m6_last_output())
          end,
          close = function()
            lib.m6_session_close()
          end,
        }
      end
    end
  end

  return nil, "cannot load vmapi/m6bridge as Lua module or LuaJIT FFI library"
end

local function open_program(bytecode_path)
  local bridge, load_err = load_bridge()
  if not bridge then
    return nil, load_err
  end
  if not bridge.open(bytecode_path) then
    return nil, "embedded MoarVM session could not be opened"
  end

  local program = { bytecode_path = bytecode_path, bridge = bridge, closed = false }

  function program:import(name)
    return function(value)
      local ret, captured_or_err = self.bridge.call(self.bytecode_path, name, math.floor(value or 0))
      if ret == nil then
        error(captured_or_err)
      end
      return ret, captured_or_err or ""
    end
  end

  function program:close()
    if not self.closed then
      self.bridge.close()
      self.closed = true
    end
  end

  return program
end

local function main(args)
  local n = tonumber(args[1] or "7")
  local arg2 = args[2]
  local arg3 = args[3]
  local whole
  local bytecode_path
  local vm_tool

  if not n then
    io.stderr:write("Usage: lua app.lua <n> [compiled.moarvm | hlvm_tool] [output.moarvm]\n")
    return 1
  end

  ensure_output_dir()

  whole = math.floor(n)
  if looks_like_bytecode_path(arg2) then
    bytecode_path = arg2
  else
    vm_tool = arg2 or "../task1_v6/hlvm_moar6"
    bytecode_path = arg3 or string.format("output/generated_%d.moarvm", whole)
    local built_path, build_err = build_bytecode(whole, vm_tool, bytecode_path)
    if not built_path then
      io.stderr:write(build_err .. "\n")
      return 2
    end
    bytecode_path = built_path
  end

  local program, open_err = open_program(bytecode_path)
  if not program then
    io.stderr:write(open_err .. "\n")
    return 3
  end

  local ok, result_or_err = pcall(function()
    local triple_plus_one = program:import("triple_plus_one")
    local print_int = program:import("print_int")

    local result = triple_plus_one(whole)
    local print_status, print_capture = print_int(result)
    local printed_value = tostring(print_capture or ""):match("([^%r%n]+)") or ""

    print("mode=embedded-moarvm-abi")
    print("same_vm_instance=yes")
    print("input_n=" .. tostring(whole))
    print("bytecode=" .. bytecode_path)
    print("triple_plus_one_return=" .. tostring(result))
    print("print_int_return=" .. tostring(print_status))
    print("print_int_output=" .. printed_value)
    print("expected_triple_plus_one=" .. tostring(whole * 3 + 1))
  end)

  program:close()

  if not ok then
    io.stderr:write(tostring(result_or_err) .. "\n")
    return 4
  end
  return 0
end

os.exit(main(arg))
