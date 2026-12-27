"""Reproduce the DriveStats QNX profile table from the two included CSV files."""
from pathlib import Path
import csv
import math
import re

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "docs/profiles"
TARGET = ROOT / "src/engine/powertrain_data.inc"
KEYS = ("INTAKE RAIL BARO LOAD_G ASH TEMP DIST BAT SOOT DIFF MODE AMPS BAT_TEMP "
        "AIR_TEMP RPM COOLANT OIL SOC CYLINDERS GBOX GEAR LOCK HISTORY").split()
KEYS += ["CYL%d" % k for k in range(1,13)]
FAMILIES = ("gearbox", "diesel", "petrol", "electric")
KINDS = ("-", "mg/stroke", "roughness 1/s2", "roughness rad/s2",
         "correction (unit unspecified)", "roughness us")
TEMPS = ("-", "oil", "estimated oil", "TCU")

def records(name):
    with (DATA / (name+".csv")).open(encoding="utf-8-sig",newline="") as stream:
        return list(csv.DictReader(stream))

def require(ok,where):
    if not ok:
        raise ValueError(f"Invalid DriveStats profile field or route at {where}")

def compile_profiles():
    signals={}
    for s in records("signals"):
        pair=s["variant"],s["signal"]
        require(pair not in signals and pair[1] in KEYS,pair)
        signals[pair]=s
    rows=records("coverage")
    names=set()
    routes={}
    lines=["/* Generated from the bundled profile tables by scripts/build_powertrain.py. Do not edit. */",
           "static const Profile profiles[] = {"]
    for i,r in enumerate(rows):
        name=r["variant"]
        require(re.fullmatch(r"[A-Z0-9_]{1,16}",name) and name not in names,name)
        names.add(name)
        address=int(r["address"],16)
        family=FAMILIES.index(r["family"])
        indirect=("direct","list").index(r["read"])
        kind=KINDS.index(r["cylinder_metric"])
        cap=int(r["max_channels"])
        box=TEMPS.index(r["transmission_temp"])
        require(address in (0x12,0x13,0x18) and (address==0x18)==(family==0),name)
        require(not indirect or (address==0x12 and family==1),name)
        require(0<=cap<=12 and bool(kind)==bool(cap),name)
        for entry in r["F150"].split(";"):
            route=(address,int(entry,16))
            require(re.fullmatch("0F[0-9A-F]{4}",entry) and route not in routes,entry)
            routes[route]=i
        lines.append('    {"%s",0x%02X,%d,%d,%d,%d,%d,{'%(name,address,family,indirect,kind,cap,box))
        for k in KEYS:
            s=signals.pop((name,k),None)
            if not s:
                require(not r[k],(name,k))
                lines.append("        {},")
                continue
            did=s["DID"]
            width,start,size=[int(s[x]) for x in ("width_signed","offset","expected_length")]
            mul,add=s["multiplier"],s["add"]
            require(r[k]==did and re.fullmatch("[0-9A-F]{4}",did) and int(did,16)>0 and
                    r["address"]==s["address"],(name,k))
            require(abs(width) in (0,1,2,4) and (width==0)==(k in ("GEAR","LOCK")) and
                    0<=start<253 and 0<=size<=253 and (not size or start+abs(width)<=size),(name,k))
            for x in (mul,add):
                require(re.fullmatch(r"-?\d+(?:\.\d+)?(?:e[+-]?\d+)?",x) and math.isfinite(float(x)),(name,k))
            lines.append("        {0x%s,%d,%d,%d,%s,%s}, // %s"%(did,width,start,size,mul,add,k))
        lines.append("    }},")
    require(not signals and rows and routes,"end of tables")
    lines.extend(["};","static const Route routes[] = {"])
    for (a,e),i in sorted(routes.items()):
        lines.append("    {0x%02X,0x%06X,%d}, // %s"%(a,e,i,rows[i]["variant"]))
    lines.extend(["};","typedef char FieldCountMatches[(COUNT==%d)?1:-1];"%len(KEYS)])
    data=("\n".join(lines)+"\n").encode("ascii")
    if not TARGET.exists() or TARGET.read_bytes()!=data:
        TARGET.write_bytes(data)
    print(f"DriveStats profiles: {len(rows)} programs, {len(routes)} controller routes")
    return len(rows),len(routes)

if __name__=="__main__":
    compile_profiles()
