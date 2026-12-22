# SPDX-License-Identifier: GPL-3.0-or-later
"""Checks DXF files AIO-CAD wrote with ezdxf, an independent reader (CI, ADR-016).

Usage: python -I tools/ci/audit_dxf.py FILE...   (needs `pip install ezdxf`)
Fails if a file can't be read, if ezdxf's audit finds errors, or if a dimension's measurement
can't be computed. Prints the entity counts and what the audit fixed, for the log.
"""
import collections
import sys

import ezdxf


def main(paths):
    failed = False
    for path in paths:
        try:
            doc = ezdxf.readfile(path)
        except Exception as e:  # noqa: BLE001 - report any reader failure
            print(f"FAIL {path}: unreadable: {e}")
            failed = True
            continue
        auditor = doc.audit()
        msp = doc.modelspace()
        counts = collections.Counter(e.dxftype() for e in msp)
        print(f"{path}: {doc.dxfversion}, {dict(sorted(counts.items()))}")
        for f in auditor.fixes:
            print(f"  fixed: {f.message}")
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
