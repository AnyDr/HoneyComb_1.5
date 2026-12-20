"""Rebuild PROJECT_RESOURCES.xlsx from the two CSV journals and history. Python 3.9+."""
import csv
import re
from datetime import date
from decimal import Decimal
from pathlib import Path
from xml.sax.saxutils import escape
from zipfile import ZipFile, ZIP_DEFLATED, ZipInfo
from io import BytesIO
from base64 import b64decode

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
HISTORY = (ROOT / "ENGINEERING_HISTORY.md").read_text(encoding="utf-8")
TITLE = HISTORY.splitlines()[0].removeprefix("# ")
EVENTS = re.findall(r"^### ((?:ERR|EXP|DEC|OPT)-\d+)\b", HISTORY, re.M)
if len(EVENTS) != len(set(EVENTS)):
    raise ValueError("Duplicate event ID")


def read(name, header):
    with (HERE / (name + ".csv")).open(encoding="utf-8-sig", newline="") as f:
        rows = csv.reader(f)
        keys = next(rows)
        if keys != header.split(","):
            raise ValueError(f"{name} header changed")
        data = []
        for i, row in enumerate(rows, 2):
            if not row:
                continue
            if len(row) != len(keys) or not row[1] or not row[2 if name == "worklog" else 1]:
                raise ValueError(f"Check {name} row {i}")
            if row[0]:
                date.fromisoformat(row[0])
            event = row[keys.index("Event")]
            if event and event not in EVENTS:
                raise ValueError(f"Unknown event {event}")
            data.append(row)
        return keys, sorted(data, key=lambda x: x[0] or "9999")


def number(value):
    if not value:
        return None
    n = Decimal(value)
    if not n.is_finite() or n < 0:
        raise ValueError(value)
    return n


def total(values):
    known = [v for v in values if v is not None]
    return sum(known) if known else None


def show(v):
    return "Unknown" if v is None else v


def formula(expr, value):
    return (expr, value) if value is not None else "Unknown"


def span(sheet, col, rows):
    return f"{sheet}!{col}4:{col}{max(4, len(rows)+3)}"


def report():
    ph, purchases = read("purchases", "Date,Item,Manufacturer,Part Number,Quantity,Unit EUR,Shipping EUR,Refund EUR,Category,Supplier,Version,Status,Event,Notes")
    wh, work = read("worklog", "Date,Session,Activity,Category,Hours,Confidence,Rework,Event,Version,Notes")
    money, hours, fixes, losses = [], [], [], []
    for i, row in enumerate(purchases, 4):
        qty, price, shipping, refund = map(number, row[4:8])
        row[4:8] = [qty, price, shipping, refund]
        cost = None if qty is None or price is None else qty*price + (shipping or 0) - (refund or 0)
        if row[11] in ("Reused", "Transferred in"):
            if cost:
                raise ValueError("Record a reused part at zero incremental cost")
            cost = 0
        if row[12].startswith("ERR-"):
            losses.append(cost)
        money.append(cost)
        row.extend([formula(f"E{i}*F{i}+G{i}-H{i}", cost),
                    formula(f"SUM(O4:O{i})", total(money))])
    for i, row in enumerate(work, 4):
        h = number(row[4])
        if row[5] not in ("Confirmed", "Estimated", "Unknown") or (h is None) != (row[5] == "Unknown"):
            raise ValueError(f"Check confidence for {row[1]}")
        if not row[0] or row[6] not in ("Yes", "No", "Unknown"):
            raise ValueError(f"Check date and rework for {row[1]}")
        row[4] = h
        hours.append(h)
        fixes.append(h if row[6] == "Yes" else 0 if row[6] == "No" and h is not None else None)
        row.extend([formula(f'IF(G{i}="Yes",E{i},0)', fixes[-1]),
                    formula(f"SUM(E4:E{i})", total(hours))])
    p, w = total(money), total(hours)
    rework = total(fixes) if None not in fixes else None
    summary = Sheet(TITLE, "Recorded amounts only. Missing dates and prices stay open. Edit the CSV journals and regenerate.", ["Measure", "Result", "Coverage"])
    def metric(label, value, note):
        summary.add([label, value, note], 28 if value == "Unknown" else 24)
    metric("Net purchases · EUR", formula("SUM("+span("Purchases","O",purchases)+")",p),
           f"{len(purchases)} entries, {money.count(None)} unpriced. Blank shipping and refunds add zero.")
    metric("Human hours", formula("SUM("+span("Worklog","E",work)+")",w),
           f"{hours.count(None)} entries lack time. Includes estimates where available.")
    for confidence in ("Confirmed", "Estimated"):
        value = total(h for h,r in zip(hours,work) if r[5] == confidence)
        metric(confidence+" hours", formula(f'SUMIF({span("Worklog","F",work)},"{confidence}",{span("Worklog","E",work)})',value), "Only entries with this confidence level.")
    metric("Rework hours",formula("SUM("+span("Worklog","K",work)+")",rework),"Requires complete time and rework classifications.")
    metric("Rework share · %", formula("100*B8/B5",100*rework/w if w and rework is not None else None),"Rework as a percentage of logged hours.")
    metric("Error costs · EUR",formula(f'SUMIF({span("Purchases","M",purchases)},"ERR-*",{span("Purchases","O",purchases)})',total(losses)), "Only net purchases directly attributed to an error.")
    for tag,label in [("ERR","Errors"),("EXP","Unsuccessful experiments"),("DEC","Decisions"),("OPT","Optimisations")]:
        metric(label,sum(e.startswith(tag) for e in EVENTS),"Recorded in ENGINEERING_HISTORY.md")
    dates = dict(re.findall(r"^(Start|Completion) date — (\d{4}-\d{2}-\d{2})$", HISTORY,re.M))
    for k in ("Start","Completion"):
        metric(k+" date", dates.get(k,"Unknown"),"Requires an explicit project date in the journal.")
    metric("Elapsed days", (date.fromisoformat(dates["Completion"])-date.fromisoformat(dates["Start"])).days if len(dates)==2 else "Unknown","Calendar days between confirmed dates.")
    buy = Sheet("Purchases", "EUR per unit. Enter shipping just once per order and refunds as positive amounts.",ph+["Net EUR","Running EUR"])
    log = Sheet("Worklog", "Decimal hours of human work. Unknown durations are excluded from totals.",wh+["Rework h","Running h"])
    for sheet,rows in [(buy,purchases),(log,work)]:
        for row in rows:
            sheet.add(row)
    stats = Sheet("Analytics","Known amounts by activity, version and month. Running totals appear in the two journals.",["Breakdown","Net EUR","Hours","Rework h","Cost to date","Hours to date"])
    for title,pi,wi in [("Category",8,3),("Version",10,8),("Month",0,0)]:
        def key(row,index):
            return (row[index][:7] if title=="Month" else row[index]) or "Unspecified"
        stats.add([title],24,True)
        cumulative_p, cumulative_w = [], []
        for k in sorted({key(r,pi) for r in purchases}|{key(r,wi) for r in work}):
            def group(values,rows,index):
                return total(v for v,r in zip(values,rows) if key(r,index)==k)
            a,b,c = group(money,purchases,pi),group(hours,work,wi),group(fixes,work,wi)
            vals = [k,show(a),show(b),show(c)]
            if title=="Month" and k!="Unspecified":
                cumulative_p.append(a)
                cumulative_w.append(b)
                vals.extend([show(total(cumulative_p)),show(total(cumulative_w))])
            stats.add(vals)
    return [summary,buy,log,stats]


class Sheet:
    def __init__(self,title,note,headers):
        self.rows, self.merges = [], []
        self.end = chr(64+len(headers))
        self.add([title],4,True)
        self.add([note],8,True)
        self.add(headers,12)

    def add(self,values,style=None,merge=False):
        i = len(self.rows)+1
        if merge:
            self.merges.append(f"A{i}:{self.end}{i}")
        cells = []
        for j,v in enumerate(values):
            if v is None or v=="":
                continue
            fmt = style or (16 if i%2==0 else 20)
            if isinstance(v,tuple):
                value = f'<x:f>{escape(v[0])}</x:f><x:v>{v[1]}</x:v>'
                fmt = 29
            elif isinstance(v,str):
                value = f'<x:is><x:t>{escape(v)}</x:t></x:is>'
            else:
                value = f'<x:v>{v}</x:v>'
            kind = "inlineStr" if isinstance(v,str) else "n"
            cells.append(f'<x:c r="{chr(65+j)}{i}" s="{fmt}" t="{kind}">{value}</x:c>')
        height = 32 if i<=3 else 48
        self.rows.append(f'<x:row r="{i}" ht="{height}" customHeight="1">'+"".join(cells)+"</x:row>")

    def render(self,template):
        prefix = template.decode().split("<x:sheetData>")[0]
        prefix = prefix.replace('workbookViewId="0" />','workbookViewId="0"><x:pane ySplit="3" topLeftCell="A4" activePane="bottomLeft" state="frozen"/></x:sheetView>')
        body = "<x:sheetData>"+"".join(self.rows)+"</x:sheetData>"
        if self.end in ("P","L") and len(self.rows)>3:
            body += f'<x:autoFilter ref="A3:{self.end}{len(self.rows)}"/>'
        merges = "".join(f'<x:mergeCell ref="{m}"/>' for m in self.merges)
        return prefix+body+f'<x:mergeCells count="{len(self.merges)}">{merges}</x:mergeCells></x:worksheet>'


# Embedded blank four-sheet Excel layout, with styles and column widths only.
LAYOUT = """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
hCc/eBLNwNMJT5fh2YRny/B8wvMLHs/AiwkvZuDoUgJXs9vWtLaj5ACUneQy2N+bGALtlmZqqI1y
kXPzaj4ZsZqzl7mvkkMgSQJJ4iTlfEkaSFIniZP5liywZN5SzLfkgSV3FlvmuZYisBTesmBz14Fl
7S0LdrcMLKW3XP/b8n37/dlBwfvUfAFQSwMEFAAAAAAABniUXdJrAHMoAQAAKAEAAAsAAABfcmVs
cy8ucmVsc++7vzw/eG1sIHZlcnNpb249IjEuMCIgZW5jb2Rpbmc9InV0Zi04Ij8+PFJlbGF0aW9u
c2hpcHMgeG1sbnM9Imh0dHA6Ly9zY2hlbWFzLm9wZW54bWxmb3JtYXRzLm9yZy9wYWNrYWdlLzIw
MDYvcmVsYXRpb25zaGlwcyI+PFJlbGF0aW9uc2hpcCBUeXBlPSJodHRwOi8vc2NoZW1hcy5vcGVu
eG1sZm9ybWF0cy5vcmcvb2ZmaWNlRG9jdW1lbnQvMjAwNi9yZWxhdGlvbnNoaXBzL29mZmljZURv
Y3VtZW50IiBUYXJnZXQ9Ii94bC93b3JrYm9vay54bWwiIElkPSJSYTJkNmQ0YzhhMDlhNDlkOCIg
Lz48L1JlbGF0aW9uc2hpcHM+UEsDBBQAAAAIAAZ4lF0UH+cyQgEAAM8EAAAaAAAAeGwvX3JlbHMv
d29ya2Jvb2sueG1sLnJlbHPN1LtOwzAUBuBXibwTx43jC2rahYW19AV8ObmoSRzZLqTPxsAj8QqI
gpCLGFgqdfHwW/r1+RzJ769v6+0yDtkz+NC7qUYkL1AGk3G2n9oaHWNzJ9B2s97BoGLvptD1c8iW
cZhCjboY53uMg+lgVCF3M0zLODTOjyqG3PkWz8ocVAt4VRQM+7QDXXZm+9MM/2l0TdMbeHDmOMIU
/yjGIZ4GCCjbK99CrBFehu8sX8YBZY+2RjtWrkApIyXRnAJjKMNXA8UORrj0nKOvkySqsiw0CNJY
URlqCFxTFTrlwT5F30/t72mlVwlPkFJLwbiijFEr6DV5L84fQgcQL2k/8ecDAGI6PV4xoQvKtFSS
mkbdAG+VLldbLisuSgUVVYTfAK9Ml6ultkIzxo2kUugb4NF0uVwSDkyThhBaSnvm4YtvafMBUEsD
BBQAAAAIAAZ4lF3DxSAoIgEAAO4EAAATAAAAW0NvbnRlbnRfVHlwZXNdLnhtbM2UwUoDMRCGX2XJ
VZq0VUSk2x7Uqwr6AiE7uxuaTEJmum6fzYOP5CtIUykiwlLcQi+Zy+T/vv8yn+8fi1XvXdFBIhuw
FDM5FQWgCZXFphQbric3YrVcvG4jUNF7h1SKljneKkWmBa9JhgjYe1eH5DWTDKlRUZu1bkDNp9Nr
ZQIyIE94lyGWi3uo9cZx8dAz4B7beyeKu/3eDlUKHaOzRrMNqDqsfkEmoa6tgSqYjQdkSTGBrqgF
YO9kntJrixc5WP3JTODoOOh3K5nA5R1qbaQD4qmDlGwFxbNO/Kg9lEL1ThFvHZAcuWEOHUJzCx72
7+zfAjlmsGyrE1QvnCw2o3f+mT0k8hbSOn8klcdsZJlD/rEi83MRuTwXkauTi6h8vZZfUEsBAhQD
FAAAAAgABniUXU4s7toRAQAA0AIAAA8AAAAAAAAAAAAAAKSBAAAAAHhsL3dvcmtib29rLnhtbFBL
AQIUAxQAAAAIAAZ4lF26+QQ9lwIAAGAaAAANAAAAAAAAAAAAAACkgT4BAAB4bC9zdHlsZXMueG1s
UEsBAhQDFAAAAAgABniUXfpcAVkDAwAA2g0AABMAAAAAAAAAAAAAAKSBAAQAAHhsL3RoZW1lL3Ro
ZW1lMS54bWxQSwECFAMUAAAACAAGeJRdDR656GUAAABzAAAAFAAAAAAAAAAAAAAApIE0BwAAeGwv
c2hhcmVkU3RyaW5ncy54bWxQSwECFAMUAAAACAAGeJRd3kba5V4BAAAWBAAAGAAAAAAAAAAAAAAA
pIHLBwAAeGwvd29ya3NoZWV0cy9zaGVldDEueG1sUEsBAhQDFAAAAAgABniUXTFOwVi9AQAAVwcA
ABgAAAAAAAAAAAAAAKSBXwkAAHhsL3dvcmtzaGVldHMvc2hlZXQyLnhtbFBLAQIUAxQAAAAIAAZ4
lF3rlFLrnwEAAFMGAAAYAAAAAAAAAAAAAACkgVILAAB4bC93b3Jrc2hlZXRzL3NoZWV0My54bWxQ
SwECFAMUAAAACAAGeJRdp244vGwBAADTBAAAGAAAAAAAAAAAAAAApIEnDQAAeGwvd29ya3NoZWV0
cy9zaGVldDQueG1sUEsBAhQDFAAAAAAABniUXdJrAHMoAQAAKAEAAAsAAAAAAAAAAAAAAKSByQ4A
AF9yZWxzLy5yZWxzUEsBAhQDFAAAAAgABniUXRQf5zJCAQAAzwQAABoAAAAAAAAAAAAAAKSBGhAA
AHhsL19yZWxzL3dvcmtib29rLnhtbC5yZWxzUEsBAhQDFAAAAAgABniUXcPFICgiAQAA7gQAABMA
AAAAAAAAAAAAAKSBlBEAAFtDb250ZW50X1R5cGVzXS54bWxQSwUGAAAAAAsACwDVAgAA5xIAAAAA
"""


if __name__ == "__main__":
    sheets = report()
    out = ROOT / "PROJECT_RESOURCES.xlsx"
    tmp = out.with_suffix(".xlsx.tmp")
    with ZipFile(BytesIO(b64decode(LAYOUT))) as template, ZipFile(tmp,"w") as archive:
        for path in template.namelist():
            data = template.read(path)
            if path.startswith("xl/worksheets/sheet"):
                data = sheets[int(path[-5])-1].render(data)
            archive.writestr(ZipInfo(path),data,compress_type=ZIP_DEFLATED)
    tmp.replace(out)
