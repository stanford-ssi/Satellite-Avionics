"""Parts and their nets read from the schematic, for the checks that need no layout.

kboard.Board.parts() gives the same records from a board. Before the board has been
updated from a changed schematic, the board's parts are the old ones, so the
capacitor-voltage and team-list checks read the schematic through this module instead
(run.sh --schematic). The records come from KiCad's own netlist export.
"""
import subprocess


class _Q(str):
    """A quoted string in the netlist, kept distinct from a bare token."""


def _parse(text):
    i, n = 0, len(text)
    stack, cur = [], []
    while i < n:
        c = text[i]
        if c == "(":
            stack.append(cur)
            cur = []
            i += 1
        elif c == ")":
            done = cur
            cur = stack.pop()
            cur.append(done)
            i += 1
        elif c == '"':
            j, buf = i + 1, []
            while text[j] != '"':
                if text[j] == "\\":
                    buf.append(text[j + 1])
                    j += 2
                else:
                    buf.append(text[j])
                    j += 1
            cur.append(_Q("".join(buf)))
            i = j + 1
        elif c.isspace():
            i += 1
        else:
            j = i
            while j < n and not text[j].isspace() and text[j] not in "()":
                j += 1
            cur.append(text[i:j])
            i = j
    return cur[0]


def _kids(node, head):
    return [k for k in node if isinstance(k, list) and k and k[0] == head]


def _val(node, head, default=""):
    k = _kids(node, head)
    return k[0][1] if k and len(k[0]) > 1 else default


def export_netlist(cli, schematic, out):
    r = subprocess.run([cli, "sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(out), str(schematic)],
                       capture_output=True, text=True)
    if not out.exists():
        raise RuntimeError("kicad-cli did not export a netlist: %s" % (r.stderr or r.stdout).strip()[-300:])
    return out


def parts(netlist_path):
    """Part records shaped like kboard.Board.parts(); 'layer' is None because nothing is placed yet."""
    root = _parse(netlist_path.read_text(encoding="utf-8"))
    nets = {}
    for net in _kids(_kids(root, "nets")[0], "net"):
        for node in _kids(net, "node"):
            nets.setdefault(_val(node, "ref"), {})[_val(node, "pin")] = _val(net, "name")
    out = []
    for c in _kids(_kids(root, "components")[0], "comp"):
        fields = {}
        for group in _kids(c, "fields"):
            for f in _kids(group, "field"):
                fields[_val(f, "name")] = f[2] if len(f) > 2 else ""
        flags = {_val(p, "name") for p in _kids(c, "property")}
        ref = _val(c, "ref")
        out.append({
            "ref": ref, "value": _val(c, "value"), "footprint": _val(c, "footprint"), "layer": None,
            "dnp": "dnp" in flags, "no_bom": "exclude_from_bom" in flags,
            "fields": fields, "nets": nets.get(ref, {}),
        })
    return out
