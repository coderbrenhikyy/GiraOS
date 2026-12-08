#!/usr/bin/env python3
"""Teste R3-A2 (Revisao Adversarial A2): cria um modulo-isca incluido por um entrypoint de
producao mas nunca chamado e prova que prod_reachability_check.py o acusa como INCLUIDO-MAS-NUNCA-USADO."""

import os
import sys
import tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import prod_reachability_check as prc  # noqa: E402


def main() -> int:
    decoy_hdr = os.path.join(ROOT, "kernel", "_r3_decoy_unused_probe.hpp")
    decoy_cpp = os.path.join(ROOT, "kernel", "_r3_decoy_entry_probe.cpp")
    try:
        with open(decoy_hdr, "w", encoding="utf-8") as f:
            f.write("#pragma once\nnamespace decoy { inline int never_called_fn() { return 42; } }\n")
        with open(decoy_cpp, "w", encoding="utf-8") as f:
            f.write('#include "_r3_decoy_unused_probe.hpp"\nint decoy_entry() { return 0; }\n')

        rc, errors, unused = prc.run_check(
            extra_critical={"kernel/_r3_decoy_unused_probe.hpp": ["decoy::never_called_fn"]},
            extra_entrypoints=["kernel/_r3_decoy_entry_probe.cpp"],
        )
        assert rc == 1, f"Expected FAIL (rc=1) for unused decoy, got rc={rc}"
        assert any("INCLUIDO-MAS-NUNCA-USADO: kernel/_r3_decoy_unused_probe.hpp" in e for e in errors), (
            f"Expected INCLUIDO-MAS-NUNCA-USADO error, got: {errors}"
        )
        print("PASS: r3_reachability_decoy_test (modulo-isca incluido e nunca chamado foi ACUSADO corretamente)")
        return 0
    finally:
        for p in (decoy_hdr, decoy_cpp):
            if os.path.exists(p):
                os.remove(p)


if __name__ == "__main__":
    raise SystemExit(main())
