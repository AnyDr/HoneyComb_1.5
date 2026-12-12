"""Validate the approved workbook and generate the read-only LED geometry module.

Run: python -B tools/generate_led_geometry.py [--check]
Only the Python standard library is required. Parsing and structural validation
are separate from the source hash gate so malformed fixtures can be inspected.
"""

import argparse
from collections import Counter
from dataclasses import dataclass
from decimal import Decimal, DecimalException, ROUND_HALF_UP, localcontext
from hashlib import sha256
import os
from pathlib import Path
import posixpath
import re
import sys
import tempfile
from zipfile import BadZipFile, ZipFile
from io import BytesIO
import xml.etree.ElementTree as ET

EXPECTED_SOURCE_SHA256 = "891e3a52a09dd1972f3cb3cac82f167b4da8648454c79fc6c33cf8011fa10d31"
SOURCE_RELATIVE_PATH = "docs/references/honeycomb_led_address_map.xlsx"
OUTPUT_RELATIVE_PATH = "main/geometry/led_geometry.c"
LED_COUNT = 888
SEGMENT_COUNT = 74
LEDS_PER_SEGMENT = 12
JUMPER_COUNT = 15
UNITS_PER_MM = 10
MAX_COORDINATE = Decimal(65535) / UNITS_PER_MM
JUMPER_THRESHOLD = Decimal(35)
NS = {
    "s": "http://schemas.openxmlformats.org/spreadsheetml/2006/main",
    "r": "http://schemas.openxmlformats.org/officeDocument/2006/relationships",
}
CELL_REFERENCE = re.compile(r"([A-Z]+)([1-9][0-9]*)\Z")
NUMERIC_VALUE = re.compile(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[eE][+-]?[0-9]+)?\Z")
HEADERS = {
    "LED Map": (
        "LED Address (0-based)", "Segment (1\u201374)", "LED in segment (1\u201312)",
        "Geometry reference", "X (mm)", "Y (mm)", "DXF POINT handle",
        "DXF representation", "Verified manually",
    ),
    "Segments": (
        "Segment", "First LED address", "Last LED address", "DATA direction", "Orientation",
        "First X (mm)", "First Y (mm)", "Last X (mm)", "Last Y (mm)", "Pitch (mm)",
        "Gap to next (mm)", "Connection type", "Wiring checked",
    ),
    "Jumpers": (
        "From segment", "Last LED address", "To segment", "First LED address",
        "Distance (mm)", "Review status", "Notes",
    ),
}
SHEET_NAMES = (*HEADERS, "Guide & Checks")
GUIDE_FORMULAS = {
    "B19": "COUNTA('LED Map'!A2:A889)",
    "B20": "COUNTA(Segments!A2:A75)",
    "B21": "MIN('LED Map'!A2:A889)",
    "B22": "MAX('LED Map'!A2:A889)",
    "B23": "SUM('LED Map'!A2:A889)-393828",
}


class ValidationError(ValueError):
    """The source is not the approved, internally consistent geometry workbook."""


@dataclass(frozen=True)
class Cell:
    reference: str
    value: str
    kind: str
    formula: str | None = None


@dataclass(frozen=True)
class Worksheet:
    name: str
    cells: tuple[Cell, ...]


@dataclass(frozen=True)
class GeometryPoint:
    address: int
    segment: int
    local_index: int
    x_mm: Decimal
    y_mm: Decimal
    x10: int
    y10: int


@dataclass(frozen=True)
class GeometryData:
    source_sha256: str
    points: tuple[GeometryPoint, ...]


def parse_workbook(data: bytes) -> tuple[Worksheet, ...]:
    """Read XLSX values/formulas without executing formulas or writing files."""
    try:
        with ZipFile(BytesIO(data)) as workbook:
            names = workbook.namelist()
            if len(names) != len(set(names)):
                raise ValidationError("Duplicate ZIP members in workbook")

            def xml(member):
                return ET.fromstring(workbook.read(member))

            relationships = {}
            for item in xml("xl/_rels/workbook.xml.rels"):
                identity = item.attrib["Id"]
                if identity in relationships:
                    raise ValidationError("Duplicate workbook relationship")
                relationships[identity] = item.attrib
            strings = []
            if "xl/sharedStrings.xml" in names:
                strings = ["".join(item.itertext()) for item in
                           xml("xl/sharedStrings.xml").findall("s:si", NS)]
            sheets = []
            for sheet in xml("xl/workbook.xml").findall("s:sheets/s:sheet", NS):
                relation = relationships[sheet.attrib["{" + NS["r"] + "}id"]]
                if relation.get("TargetMode") == "External" or not relation["Type"].endswith("/worksheet"):
                    raise ValidationError("Worksheet relationship must be internal")
                target = relation["Target"]
                member = target.lstrip("/") if target.startswith("/") else posixpath.normpath("xl/" + target)
                if not member.startswith("xl/worksheets/") or ".." in member.split("/"):
                    raise ValidationError("Unexpected worksheet relationship target")
                root = xml(member)
                if sheet.attrib["name"] in HEADERS and root.findall("s:mergeCells/s:mergeCell", NS):
                    raise ValidationError("Merged cells are not allowed in authoritative tables")
                data_blocks = root.findall("s:sheetData", NS)
                if len(data_blocks) != 1:
                    raise ValidationError("Worksheet must contain exactly one sheetData block")
                sheet_data = data_blocks[0]
                cells = []
                previous_row = 0
                references = set()
                for row in sheet_data.findall("s:row", NS):
                    row_index = int(row.attrib["r"])
                    if row_index <= previous_row:
                        raise ValidationError("Duplicate or unordered worksheet rows")
                    previous_row = row_index
                    for cell in row.findall("s:c", NS):
                        reference = cell.attrib["r"]
                        match = CELL_REFERENCE.fullmatch(reference)
                        if not match or int(match[2]) != row_index or reference in references:
                            raise ValidationError("Invalid or duplicate worksheet cell reference")
                        references.add(reference)
                        kind = cell.attrib.get("t", "n")
                        if kind not in ("n", "s", "str", "inlineStr", "b", "e", "d"):
                            raise ValidationError("Unexpected cell type")
                        raw = cell.findtext("s:v", default="", namespaces=NS)
                        if kind == "s" and raw:
                            index = int(raw)
                            if index < 0 or index >= len(strings):
                                raise ValidationError("Invalid shared-string index")
                            value = strings[index]
                        elif kind == "inlineStr":
                            inline = cell.find("s:is", NS)
                            value = "".join(inline.itertext()) if inline is not None else ""
                        else:
                            value = raw
                        formula_node = cell.find("s:f", NS)
                        formula = "".join(formula_node.itertext()) if formula_node is not None else None
                        cells.append(Cell(reference, value, kind, formula))
                sheets.append(Worksheet(sheet.attrib["name"], tuple(cells)))
            return tuple(sheets)
    except ValidationError:
        raise
    except (BadZipFile, ET.ParseError, KeyError, IndexError, TypeError, ValueError) as error:
        raise ValidationError(f"Malformed XLSX structure: {error}") from error


def _cells(sheet):
    cells = {}
    for cell in sheet.cells:
        if not CELL_REFERENCE.fullmatch(cell.reference) or cell.reference in cells:
            raise ValidationError(f"{sheet.name}: invalid or duplicate cell")
        cells[cell.reference] = cell
    return cells


def _table(sheet, headers, count):
    cells = _cells(sheet)
    columns = tuple(chr(ord("A") + i) for i in range(len(headers)))
    for column, header in zip(columns, headers):
        cell = cells.get(column + "1")
        if cell is None or cell.formula is not None or cell.value != header:
            raise ValidationError(f"{sheet.name}!{column}1: unexpected column header")
    for reference, cell in cells.items():
        match = CELL_REFERENCE.fullmatch(reference)
        if cell.formula is not None:
            raise ValidationError(f"{sheet.name}!{reference}: formulas are not allowed")
        if cell.value and (match[1] not in columns or int(match[2]) > count + 1):
            raise ValidationError(f"{sheet.name}!{reference}: unexpected table structure")
    return [{column: cells.get(f"{column}{row}") for column in columns}
            for row in range(2, count + 2)]


def _number(cell, label, allow_formula=False):
    if cell is None or cell.kind != "n" or not NUMERIC_VALUE.fullmatch(cell.value):
        raise ValidationError(f"{label}: a numeric cell is required")
    if cell.formula is not None and not allow_formula:
        raise ValidationError(f"{label}: formulas are not allowed")
    value = Decimal(cell.value)
    if not value.is_finite():
        raise ValidationError(f"{label}: coordinate/value must be finite")
    return value


def _integer(cell, label, allow_formula=False):
    value = _number(cell, label, allow_formula)
    if value != value.to_integral_value():
        raise ValidationError(f"{label}: an integer is required")
    return int(value)


def _text(cell):
    return cell.value if cell is not None else ""


def quantize_mm(value: Decimal) -> int:
    """Round a nonnegative millimetre coordinate to uint16 tenths, HALF_UP."""
    if not isinstance(value, Decimal) or not value.is_finite() or not 0 <= value <= MAX_COORDINATE:
        raise ValidationError("Coordinate is outside uint16 0.1 mm representation")
    with localcontext() as context:
        context.prec = max(28, len(value.as_tuple().digits) + 4)
        result = int((value * UNITS_PER_MM).quantize(Decimal(1), rounding=ROUND_HALF_UP))
    if not 0 <= result <= 65535:
        raise ValidationError("Rounded coordinate is outside uint16 range")
    return result


def _distance(first, last):
    return ((last.x_mm - first.x_mm) ** 2 + (last.y_mm - first.y_mm) ** 2).sqrt()


def _validate_guide(sheet, points, segments, jumpers):
    cells = _cells(sheet)
    expected_text = {
        "A1": "HONEYCOMB LAMP \u2014 ELECTRICAL LED POSITION MAP",
        "A3": "LED addresses", "A4": "Segments", "A5": "LED per segment",
        "A6": "Non-adjacent jumps", "A7": "Index range", "B7": "0\u2013887 (zero-based)",
        "A8": "Coordinate origin", "B8": "Lower-left of rotated Fusion DXF reference frame",
        "A9": "Orientation", "B9": "Horizontal; wider side to the left, as approved",
        "A10": "Coordinate units", "B10": "Millimetres; same precision as extracted CSV",
        "A12": "Sequence", "B12": "Segment 1 \u2192 74; each segment has 12 LEDs",
        "A15": "Jumper threshold", "B15": "Gap > 35 mm between last/first LED on consecutive sides",
        "A16": "Scope", "B16": "Physical geometry + drawing-based electrical mapping; segments 52, 62 and 72-74 corrected from operator-confirmed diagram, full physical verification pending",
        "A19": "LED table record count", "A20": "Segment table record count",
        "A21": "Address min", "A22": "Address max", "A23": "Address total vs expected",
    }
    for reference, expected in expected_text.items():
        cell = cells.get(reference)
        if cell is None or cell.value != expected or cell.formula is not None:
            raise ValidationError(f"Guide & Checks!{reference}: unexpected source convention")
    counts = {"B3": len(points), "B4": len(segments), "B5": LEDS_PER_SEGMENT, "B6": len(jumpers)}
    checks = {
        "B19": len(points), "B20": len(segments),
        "B21": min(point.address for point in points),
        "B22": max(point.address for point in points),
        "B23": sum(point.address for point in points) - sum(range(LED_COUNT)),
    }
    for reference, expected in counts.items():
        cell = cells.get(reference)
        if cell is None or cell.formula is not None or cell.value != str(expected):
            raise ValidationError(f"Guide & Checks!{reference}: inconsistent source count")
    formulas = {cell.reference: cell.formula for cell in sheet.cells if cell.formula is not None}
    if formulas != GUIDE_FORMULAS:
        raise ValidationError("Guide & Checks: unexpected validation formulas")
    for reference, expected in checks.items():
        if _integer(cells.get(reference), f"Guide & Checks!{reference}", True) != expected:
            raise ValidationError(f"Guide & Checks!{reference}: stale worksheet check")


def validate_workbook(sheets: tuple[Worksheet, ...]) -> tuple[GeometryPoint, ...]:
    """Validate all authoritative fields without requiring the canonical hash."""
    try:
        with localcontext() as context:
            context.prec = 40
            return _validate_workbook(sheets)
    except ValidationError:
        raise
    except (DecimalException, KeyError, IndexError, TypeError, ValueError) as error:
        raise ValidationError(f"Malformed workbook data: {error}") from error


def _validate_workbook(sheets):
    if tuple(sheet.name for sheet in sheets) != SHEET_NAMES:
        raise ValidationError("Expected exactly LED Map, Segments, Jumpers, Guide & Checks worksheets")
    led_rows = _table(sheets[0], HEADERS["LED Map"], LED_COUNT)
    segment_rows = _table(sheets[1], HEADERS["Segments"], SEGMENT_COUNT)
    jumper_rows = _table(sheets[2], HEADERS["Jumpers"], JUMPER_COUNT)
    points = []
    references = []
    handles = []
    for index, row in enumerate(led_rows):
        label = f"LED Map row {index + 2}"
        address = _integer(row["A"], label + " address")
        segment = _integer(row["B"], label + " segment")
        local_index = _integer(row["C"], label + " local index")
        x = _number(row["E"], label + " X")
        y = _number(row["F"], label + " Y")
        if not 1 <= segment <= SEGMENT_COUNT or not 1 <= local_index <= LEDS_PER_SEGMENT:
            raise ValidationError(label + ": invalid segment membership or local index")
        if not all(_text(row[column]) for column in ("D", "G", "H")):
            raise ValidationError(label + ": missing geometry provenance")
        references.append(_text(row["D"]))
        handles.append(_text(row["G"]))
        points.append(GeometryPoint(address, segment, local_index, x, y, quantize_mm(x), quantize_mm(y)))
    addresses = [point.address for point in points]
    if len(set(addresses)) != LED_COUNT or set(addresses) != set(range(LED_COUNT)):
        raise ValidationError("LED Map: missing, duplicate or out-of-range electrical address")
    if addresses != list(range(LED_COUNT)):
        raise ValidationError("LED Map: electrical address row order must remain 0..887")
    if len(set(references)) != LED_COUNT or len(set(handles)) != LED_COUNT:
        raise ValidationError("LED Map: duplicate geometry reference or DXF handle")
    if len({(point.x_mm, point.y_mm) for point in points}) != LED_COUNT:
        raise ValidationError("LED Map: duplicate physical coordinate")
    if Counter(point.segment for point in points) != Counter({i: LEDS_PER_SEGMENT for i in range(1, SEGMENT_COUNT + 1)}):
        raise ValidationError("LED Map: exactly 12 LEDs per segment are required")

    segments = {}
    for index, row in enumerate(segment_rows):
        segment = _integer(row["A"], f"Segments row {index + 2} ID")
        if segment != index + 1:
            raise ValidationError("Segments: missing, duplicate or reordered segment ID")
        first = _integer(row["B"], f"Segment {segment} first address")
        last = _integer(row["C"], f"Segment {segment} last address")
        members = [point for point in points if point.segment == segment]
        if [point.address for point in members] != list(range(first, last + 1)) or len(members) != LEDS_PER_SEGMENT:
            raise ValidationError(f"Segment {segment}: LED membership does not match address endpoints")
        if [point.local_index for point in members] != list(range(1, LEDS_PER_SEGMENT + 1)):
            raise ValidationError(f"Segment {segment}: local indices must be 1..12 in electrical order")
        start, end = members[0], members[-1]
        reported = tuple(_number(row[column], f"Segment {segment} {column}") for column in ("F", "G", "H", "I"))
        if reported != (start.x_mm, start.y_mm, end.x_mm, end.y_mm):
            raise ValidationError(f"Segment {segment}: endpoint coordinates disagree with LED Map")
        dx, dy = end.x_mm - start.x_mm, end.y_mm - start.y_mm
        direction = _text(row["D"])
        valid_direction = ((direction == "E" and dx > 0) or (direction == "W" and dx < 0) or
                           (direction == "N" and dx == 0 and dy > 0) or
                           (direction == "S" and dx == 0 and dy < 0))
        orientation = _text(row["E"])
        valid_orientation = ((orientation == "vertical" and dx == 0 and dy != 0) or
                             (orientation == "diagonal_up" and dx * dy > 0) or
                             (orientation == "diagonal_down" and dx * dy < 0))
        if not valid_direction or not valid_orientation:
            raise ValidationError(f"Segment {segment}: inconsistent direction/orientation")
        pitch = _number(row["J"], f"Segment {segment} pitch")
        expected_pitch = (_distance(start, end) / (len(members) - 1)).quantize(
            Decimal("0.000001"), rounding=ROUND_HALF_UP)
        if pitch <= 0 or pitch != expected_pitch:
            raise ValidationError(f"Segment {segment}: inconsistent LED pitch")
        segments[segment] = (row, start, end)

    expected_jumpers = set()
    for segment, (row, start, end) in segments.items():
        if segment == SEGMENT_COUNT:
            if _text(row["K"]) or _text(row["L"]) != "END":
                raise ValidationError("Last segment must terminate without a next-segment gap")
            continue
        next_start = segments[segment + 1][1]
        if end.address + 1 != next_start.address:
            raise ValidationError(f"Segment {segment}: discontinuous electrical routing")
        gap = _distance(end, next_start)
        reported_gap = _number(row["K"], f"Segment {segment} next gap")
        if gap.quantize(Decimal("0.001"), rounding=ROUND_HALF_UP) != reported_gap:
            raise ValidationError(f"Segment {segment}: inconsistent next-segment distance")
        connection = "jumper / check" if gap > JUMPER_THRESHOLD else "adjacent"
        if _text(row["L"]) != connection:
            raise ValidationError(f"Segment {segment}: inconsistent connection type")
        if gap > JUMPER_THRESHOLD:
            expected_jumpers.add(segment)
    if len(expected_jumpers) != JUMPER_COUNT:
        raise ValidationError("Segments: exactly 15 non-adjacent jumps are required")

    seen_jumpers = set()
    for index, row in enumerate(jumper_rows):
        source = _integer(row["A"], f"Jumper {index + 1} source")
        last = _integer(row["B"], f"Jumper {index + 1} last address")
        target = _integer(row["C"], f"Jumper {index + 1} target")
        first = _integer(row["D"], f"Jumper {index + 1} first address")
        if source not in expected_jumpers or source in seen_jumpers or target != source + 1:
            raise ValidationError(f"Jumper {index + 1}: invalid or duplicate segment connection")
        end, next_start = segments[source][2], segments[target][1]
        if last != end.address or first != next_start.address or first != last + 1:
            raise ValidationError(f"Jumper {index + 1}: inconsistent electrical address continuity")
        distance = _number(row["E"], f"Jumper {index + 1} distance")
        if _distance(end, next_start).quantize(Decimal("0.001"), rounding=ROUND_HALF_UP) != distance:
            raise ValidationError(f"Jumper {index + 1}: inconsistent distance")
        seen_jumpers.add(source)
    if seen_jumpers != expected_jumpers:
        raise ValidationError("Jumpers do not match segment connection metadata")
    _validate_guide(sheets[3], points, segments, seen_jumpers)
    return tuple(points)


def load_geometry(source: Path | str) -> GeometryData:
    data = Path(source).read_bytes()
    digest = sha256(data).hexdigest()
    if digest != EXPECTED_SOURCE_SHA256:
        raise ValidationError(f"Source SHA-256 changed: expected {EXPECTED_SOURCE_SHA256}, got {digest}")
    return GeometryData(digest, validate_workbook(parse_workbook(data)))


def render_c(data: GeometryData) -> str:
    if data.source_sha256 != EXPECTED_SOURCE_SHA256 or len(data.points) != LED_COUNT:
        raise ValidationError("Generation requires the approved complete geometry data")
    if any(point.address != address or not 0 <= point.x10 <= 65535 or not 0 <= point.y10 <= 65535
           for address, point in enumerate(data.points)):
        raise ValidationError("Generated point order or integer range is invalid")
    # Keep the canonical V1.0 workbook immutable. Apply the owner-confirmed
    # physical reversal only after its complete structural validation.
    first, last = 804, 815
    if [p.address for p in data.points if p.segment == 68] != list(range(first, last + 1)):
        raise ValidationError("Segment 68 does not match the approved address interval")
    coordinates = [(point.x10, point.y10) for point in data.points]
    coordinates[first:last + 1] = reversed(coordinates[first:last + 1])
    max_x = max(point.x10 for point in data.points)
    max_y = max(point.y10 for point in data.points)
    lines = [
        "/* Generated by tools/generate_led_geometry.py; do not edit manually.",
        f" * Source: {SOURCE_RELATIVE_PATH}",
        f" * SHA-256: {data.source_sha256}",
        " * Decimal ROUND_HALF_UP to 0.1 mm; electrical address order unchanged.",
        " * V1.5 correction: segment 68 (804..815) physical coordinates reversed.",
        " */",
        '#include "led_geometry.h"',
        '#include "board_config.h"',
        "",
        "static const hc_led_geometry_point_t s_positions[] = {",
    ]
    lines.extend(f"    {{{x}U, {y}U}}, /* {address} */"
                 for address, (x, y) in enumerate(coordinates))
    lines.extend([
        "};", "",
        '_Static_assert(HC_LED_GEOMETRY_UNITS_PER_MM == 10U, "Geometry coordinate scale changed");',
        '_Static_assert(sizeof(hc_led_geometry_point_t) == 4U, "Geometry point must occupy four bytes");',
        "_Static_assert(sizeof(s_positions) / sizeof(s_positions[0]) == HC_LED_PIXEL_COUNT,",
        '               "Geometry entry count must match LED addresses");',
        '_Static_assert(sizeof(s_positions) == 3552U, "Geometry table size changed");',
        f'_Static_assert({max_x}U <= UINT16_MAX && {max_y}U <= UINT16_MAX, "Geometry coordinate range overflow");',
        "",
        "esp_err_t hc_led_geometry_get_position(size_t address, hc_led_geometry_point_t *out_position)",
        "{",
        "    if (!out_position || address >= sizeof(s_positions) / sizeof(s_positions[0])) {",
        "        return ESP_ERR_INVALID_ARG;",
        "    }",
        "    *out_position = s_positions[address];",
        "    return ESP_OK;",
        "}",
    ])
    return "\n".join(lines) + "\n"


def write_output(output: Path, content: bytes) -> None:
    """Replace only the requested output after a complete successful temporary write."""
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(mode="wb", dir=output.parent,
                                         prefix=f".{output.name}.", suffix=".tmp", delete=False) as handle:
            temporary = Path(handle.name)
            handle.write(content)
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temporary, output)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)


def main(argv=None) -> int:
    project_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=project_root / SOURCE_RELATIVE_PATH)
    parser.add_argument("--output", type=Path, default=project_root / OUTPUT_RELATIVE_PATH)
    parser.add_argument("--check", action="store_true", help="validate and compare output without writing")
    args = parser.parse_args(argv)
    try:
        if args.source.resolve() == args.output.resolve():
            raise ValidationError("Source and generated output must be different files")
        geometry = load_geometry(args.source)
        content = render_c(geometry).encode("utf-8")
        if args.check:
            if not args.output.is_file() or args.output.read_text(encoding="utf-8") != content.decode("utf-8"):
                raise ValidationError("Generated output is missing, modified or stale")
            print(f"Geometry verified: {len(geometry.points)} points; source SHA-256 {geometry.source_sha256}")
        else:
            write_output(args.output, content)
            print(f"Geometry generated: {len(geometry.points)} points; 3552 coordinate bytes")
        return 0
    except (ValidationError, OSError) as error:
        print(f"Geometry generation failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
