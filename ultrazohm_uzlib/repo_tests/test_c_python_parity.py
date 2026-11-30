"""The C asserts in uz_PMSM_config.c and the Python PMSM constraints must not drift apart."""

from _repo import PMSM_CONFIG_DIR

from ultrazohm_uzlib.pmsm import PMSM_PARAMETER_CONSTRAINTS, PMSMParameters


def _c_asserted_pmsm_fields() -> set[str]:
    """Field names referenced by the uz_assert() calls in the two uz_PMSM_config assert
    functions of uz_PMSM_config.c. This is the C side of the constraint contract."""
    import re

    c_source = PMSM_CONFIG_DIR / "uz_PMSM_config.c"
    text = c_source.read_text(encoding="utf-8")
    # Isolate the two model/envelope assert functions (exclude the fitting-parameter assert).
    bodies = re.findall(
        r"void\s+uz_PMSM_config_assert(?:_model)?\s*\(\s*uz_PMSM_t\s+config\s*\)\s*\{(.*?)\}",
        text,
        re.DOTALL,
    )
    assert bodies, "Could not locate uz_PMSM_config_assert functions in uz_PMSM_config.c"
    combined = "\n".join(bodies)
    return set(re.findall(r"config\.([A-Za-z_][A-Za-z0-9_]*)", combined))


def test_c_and_python_pmsm_constraints_do_not_drift():
    """Guard against the C uz_PMSM_config_assert* checks and the Python
    PMSM_PARAMETER_CONSTRAINTS drifting apart. Field-level parity: every field the C code
    asserts must be a known parameter, every field Python constrains must be asserted in C,
    and every C field except machine_id must be validated somewhere in C."""
    asserted_fields = _c_asserted_pmsm_fields()
    c_field_names = set(PMSMParameters.C_PARAMETER_NAMES)
    python_checked = {entry.name for entry in PMSM_PARAMETER_CONSTRAINTS if entry.check is not None}

    # No stray/typo field names on the C side.
    assert asserted_fields <= c_field_names
    # Every field with a Python value-constraint is asserted on the C side.
    assert python_checked <= asserted_fields
    # machine_id is documented as intentionally not asserted in C.
    assert "machine_id" not in asserted_fields
    # Every other struct field is validated somewhere in the C asserts (directly or via a relation).
    assert c_field_names - {"machine_id"} <= asserted_fields
