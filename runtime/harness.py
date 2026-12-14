"""cpp-everything harness for Python originals: inspect, run and time them."""
import ast
import importlib.util
import io
import json
import math
import os
import sys
import time

PRIMITIVES = ("int", "float", "bool", "str")
IO_ROOTS = {"os", "sys", "subprocess", "socket", "requests", "shutil", "pathlib", "urllib", "sqlite3"}
CLOCK_ROOTS = {"time", "datetime"}
RANDOM_ROOTS = {"random", "secrets", "uuid"}


def norm_type(node):
    if node is None:
        return None
    text = ast.unparse(node).replace(" ", "").replace("typing.", "").replace("collections.abc.", "")
    if text in PRIMITIVES:
        return text
    if text == "None":
        return "none"
    for head in ("list[", "List[", "Sequence["):
        if text.startswith(head) and text.endswith("]") and text[len(head):-1] in ("int", "float", "str"):
            return "list[" + text[len(head):-1] + "]"
    return "?" + text


def root_name(node):
    while isinstance(node, ast.Attribute):
        node = node.value
    return node.id if isinstance(node, ast.Name) else None


def risks_of(fn):
    found = set()
    for node in ast.walk(fn):
        if isinstance(node, (ast.Global, ast.Nonlocal)):
            found.add("global state")
        elif isinstance(node, ast.Call):
            root = root_name(node.func)
            if isinstance(node.func, ast.Name) and root in ("open", "print", "input"):
                found.add("io")
            elif isinstance(node.func, ast.Attribute):
                if root in IO_ROOTS:
                    found.add("io")
                elif root in CLOCK_ROOTS:
                    found.add("clock")
                elif root in RANDOM_ROOTS:
                    found.add("random")
    return sorted(found)


def inspect_file(path):
    info = {"file": path, "functions": [], "imports": [], "classes": 0, "error": None}
    try:
        with open(path, encoding="utf-8") as handle:
            source = handle.read()
        tree = ast.parse(source)
    except Exception as exc:  # unreadable or not valid Python
        info["error"] = type(exc).__name__ + ": " + str(exc)
        return info
    lines = source.splitlines()
    for node in tree.body:
        if isinstance(node, ast.Import):
            info["imports"] += [alias.name.split(".")[0] for alias in node.names]
        elif isinstance(node, ast.ImportFrom):
            if node.module:
                info["imports"].append(("." * node.level) + node.module.split(".")[0])
        elif isinstance(node, ast.ClassDef):
            info["classes"] += 1
        elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            if node.name.startswith("_"):
                continue
            entry = {"name": node.name, "params": [], "ret": None, "skip": None,
                     "risks": risks_of(node), "sig": lines[node.lineno - 1].strip().rstrip(":")}
            args = node.args
            if isinstance(node, ast.AsyncFunctionDef):
                entry["skip"] = "async function"
            elif args.vararg or args.kwarg or args.kwonlyargs:
                entry["skip"] = "variadic or keyword-only parameters"
            for arg in args.posonlyargs + args.args:
                kind = norm_type(arg.annotation)
                entry["params"].append({"name": arg.arg, "type": kind or "?"})
                if entry["skip"] is None:
                    if kind is None:
                        entry["skip"] = "parameter `%s` has no type hint" % arg.arg
                    elif kind.startswith("?") or kind == "none":
                        entry["skip"] = "parameter type `%s` is not supported" % kind.lstrip("?")
            ret = norm_type(node.returns)
            entry["ret"] = ret or "?"
            if entry["skip"] is None:
                if ret is None:
                    entry["skip"] = "no return type hint"
                elif ret.startswith("?"):
                    entry["skip"] = "return type `%s` is not supported" % ret[1:]
            info["functions"].append(entry)
    return info


def enc(value):
    if value is None or isinstance(value, (bool, str, int)):
        return value
    if isinstance(value, float):
        if math.isnan(value):
            return {"$f": "nan"}
        if math.isinf(value):
            return {"$f": "inf" if value > 0 else "-inf"}
        return value
    if isinstance(value, (list, tuple)):
        return [enc(item) for item in value]
    if isinstance(value, dict):
        return {str(key): enc(item) for key, item in value.items()}
    raise TypeError("result of type %s cannot be recorded" % type(value).__name__)


def dec(value):
    if isinstance(value, dict) and len(value) == 1 and "$f" in value:
        return float(value["$f"])
    if isinstance(value, list):
        return [dec(item) for item in value]
    return value


def load(path, root):
    sys.path.insert(0, root)
    sys.path.insert(0, os.path.dirname(os.path.abspath(path)))
    name = "ce_unit_" + os.path.splitext(os.path.basename(path))[0]
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def run(path, root):
    real = sys.stdout
    sys.stdout = io.StringIO()  # the original's prints must not reach the result stream
    module = load(path, root)
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        request = json.loads(line)
        try:
            fn = getattr(module, request["fn"])
            args = [dec(arg) for arg in request["args"]]
            try:
                result = {"ok": enc(fn(*args))}
            except Exception as exc:
                result = {"err": {"class": type(exc).__name__, "message": str(exc)}}
        except Exception as exc:
            result = {"err": {"class": "$harness", "message": type(exc).__name__ + ": " + str(exc)}}
        real.write(json.dumps(result, allow_nan=False) + "\n")
    real.flush()


def bench(path, root, min_ms):
    real = sys.stdout
    sys.stdout = io.StringIO()
    module = load(path, root)
    calls = []
    for line in sys.stdin:
        if line.strip():
            request = json.loads(line)
            calls.append((getattr(module, request["fn"]), [dec(arg) for arg in request["args"]]))

    def one_pass(rounds):
        start = time.perf_counter_ns()
        for fn, args in calls:
            for _ in range(rounds):
                try:
                    fn(*args)
                except Exception:
                    pass
        return time.perf_counter_ns() - start

    one_pass(1)
    once = max(one_pass(1), 1)
    rounds = int(max(1, min(5e7, min_ms * 1e6 / once)))
    best = min(one_pass(rounds) for _ in range(3))
    real.write(json.dumps({"calls": rounds * len(calls), "ns": best}) + "\n")
    real.flush()


def main():
    mode = sys.argv[1]
    if mode == "inspect":
        for path in sys.argv[2:]:
            print(json.dumps(inspect_file(path)))
    elif mode == "run":
        run(sys.argv[2], sys.argv[3])
    elif mode == "bench":
        bench(sys.argv[2], sys.argv[3], float(sys.argv[4]))
    else:
        sys.exit("unknown mode " + mode)


if __name__ == "__main__":
    main()
