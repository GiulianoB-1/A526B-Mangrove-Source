#!/usr/bin/env python3
"""Check the real arm64 header parser and protect callable names against shadowing."""
import ast
import struct
from pathlib import Path

path = Path(__file__).with_name("p490_hang_bisect.py")
tree = ast.parse(path.read_text(), filename=str(path))
functions = {n.name for n in tree.body if isinstance(n, ast.FunctionDef)}
# Module-scope assignments (also inside if/for/with) cannot overwrite functions.
def inspect_scope(node):
    if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef, ast.Lambda)):
        return
    if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store):
        assert node.id not in functions, f"module assignment shadows function {node.id}"
    for child in ast.iter_child_nodes(node):
        inspect_scope(child)
inspect_scope(tree)
nodes = [n for n in tree.body if isinstance(n, ast.FunctionDef) and
         n.name in {"sha", "req", "read_arm64_image_header"}]
assert len(nodes) == 3
import hashlib
ns = {"struct": struct, "hashlib": hashlib}
exec(compile(ast.Module(body=nodes, type_ignores=[]), str(path), "exec"), ns)
image = bytearray(128)
struct.pack_into("<QQQ", image, 8, 0, 84934656, 10)
image[56:60] = b"ARMd"
result = ns["read_arm64_image_header"](bytes(image))
assert result == dict(file_bytes=128, header_image_size=84934656,
                      text_offset=0, flags=10, sha256=hashlib.sha256(image).hexdigest())
image[56:60] = b"BAD!"
try:
    ns["read_arm64_image_header"](bytes(image))
except SystemExit:
    pass
else:
    raise AssertionError("invalid magic accepted")
print("P490 packaging regression test PASS")
