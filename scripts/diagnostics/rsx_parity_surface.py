"""Pack synchronized RSX diagnostic readbacks into canonical surface rows."""

import math

from rsx_parity_compare import FORMATS, parse_artifact


def export_surface(source, output_dir, name, *, kind, surface_format, dtype,
                   extent, axes, shape, resolve, row_pitch, offset=0,
                   abs_tol=None, rel_tol=None):
    """Strip transport padding from a single plane, not convert its pixels.

    The caller owns synchronization, mapping and decoding of host formats.
    It must provide rows in canonical Y/X order with the declared encoding.
    Pass a readable binary stream whose logical origin is the mapped range.
    """
    desc = {
        "file": f"{name}.bin", "kind": kind, "dtype": dtype, "shape": shape,
        "surface": {"format": surface_format, "extent": extent, "axes": axes,
                    "resolve": resolve},
    }
    if abs_tol is not None:
        desc["abs_tol"] = abs_tol
    if rel_tol is not None:
        desc["rel_tol"] = rel_tol
    parse_artifact(name, desc)
    row_bytes = math.prod(shape[1:]) * FORMATS[dtype][1]
    if type(offset) is not int or offset < 0 or type(row_pitch) is not int or row_pitch < row_bytes:
        raise ValueError(f"{name}: invalid readback footprint")
    path = output_dir / desc["file"]
    source.seek(offset)
    with path.open("xb") as output:
        try:
            for row in range(shape[0]):
                if row:
                    source.seek(offset + row * row_pitch)
                data = source.read(row_bytes)
                if len(data) != row_bytes:
                    raise ValueError(f"{name}: incomplete readback at row {row}")
                output.write(data)
        except BaseException:
            output.close()
            path.unlink()
            raise
    return desc
