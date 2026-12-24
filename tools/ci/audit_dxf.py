# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks DXF files AIO-CAD wrote with ezdxf, an independent reader (CI, ADR-016).

Usage: python -I tools/ci/audit_dxf.py [--strict FILE...] FILE...   (needs `pip install ezdxf`)
Fails if a file can't be read, if ezdxf's audit finds errors, or if a dimension's measurement
can't be computed. Prints the entity counts and what the audit fixed, for the log.
Files after --strict (exports of imported files: kept content with its references) also fail
if ezdxf's recover or audit has anything to fix, such as a reference to a missing record.
"""
import collections
import sys

import ezdxf
from ezdxf import recover


def main(args):
    failed = False
    strict = False
    for path in args:
        if path == "--strict":
            strict = True
            continue
        try:
            if strict:
                doc, recovered = recover.readfile(path)
            else:
                doc, recovered = ezdxf.readfile(path), None
        except Exception as e:  # noqa: BLE001 - report any reader failure
            print(f"FAIL {path}: unreadable: {e}")
            failed = True
            continue
        auditor = doc.audit()
        msp = doc.modelspace()
        counts = collections.Counter(e.dxftype() for e in msp)
        print(f"{path}: {doc.dxfversion}, {dict(sorted(counts.items()))}")
        for name in doc.layout_names_in_taborder():
            if name != "Model":
                on = collections.Counter(e.dxftype() for e in doc.layout(name))
                print(f"  layout {name!r}: {dict(sorted(on.items()))}")
        if strict:
            objects = collections.Counter(e.dxftype() for e in doc.objects)
            print(f"  layouts {sorted(doc.layouts.names())}, objects {dict(sorted(objects.items()))}")
            for f in recovered.fixes + recovered.errors:
                print(f"  ERROR (recover): {f.message}")
                failed = True
        for f in auditor.fixes:
            print(f"  {'ERROR (strict): ' if strict else ''}fixed: {f.message}")
            failed = failed or strict
        for e in auditor.errors:
            print(f"  ERROR: {e.message}")
            failed = True
        if doc.dxfversion > "AC1009":
            for dim in msp.query("DIMENSION"):
                try:
                    dim.get_measurement()
                except Exception as e:  # noqa: BLE001
                    print(f"  ERROR: dimension {dim.dxf.handle}: {e}")
                    failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
