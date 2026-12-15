"""Regenerate the FDM/FFF material families in Resources/engineering-reference.json.

Usage: python tools/build_fdm_materials.py

Every generated entry has the id prefix "mat-fdm-" and is rebuilt from scratch on each run; all other bundled
entries are left untouched.

Data policy (matches docs/MATERIALS_AND_SHEET_STOCK.md):
  * Values are representative figures for the base polymer or filament class, taken from typical published
    datasheet/handbook ranges. They are labelled dataStatus "reference". None is manufacturer-certified.
  * Grade-level entries inherit only what the base polymer fixes (density class, glass transition, melting range,
    typical processing window). Properties that vary by vendor (strength of filled grades, TPU strength,
    filler density of metal/stone fills) are left UNSPECIFIED rather than guessed.
  * Material identity only: no printer profile, filament colour or spool product is stored.
"""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CATALOG = ROOT / "Resources" / "engineering-reference.json"
PREFIX = "mat-fdm-"
SOURCE = "Representative typical values for the generic material class (published datasheet and polymer handbook ranges); not manufacturer-certified."

# key -> (property name, unit)
UNITS = {
    "density": "kg/m^3", "tensile": "MPa", "modulus": "MPa", "nu": "1", "elong": "%", "shoreA": "Shore A", "shoreD": "Shore D",
    "hdt": "degC", "tg": "degC", "tm": "degC", "tmMax": "degC", "k": "W/(m*K)", "cte": "1e-6/K", "shrink": "%",
    "nozMin": "degC", "nozMax": "degC", "bedMin": "degC", "bedMax": "degC",
}
PROPERTY_NAME = {
    "density": "density", "tensile": "tensileStrength", "modulus": "youngsModulus", "nu": "poissonsRatio", "elong": "elongationAtBreak",
    "shoreA": "shoreAHardness", "shoreD": "shoreDHardness", "hdt": "heatDeflectionTemperature", "tg": "glassTransitionTemperature",
    "tm": "meltingTemperature", "tmMax": "meltingTemperatureMax", "k": "thermalConductivity", "cte": "thermalExpansion",
    "shrink": "shrinkage", "nozMin": "nozzleTemperatureMin", "nozMax": "nozzleTemperatureMax", "bedMin": "bedTemperatureMin", "bedMax": "bedTemperatureMax",
}

# Base polymer data. Missing key = unspecified.
BASE = {
    "PLA":   dict(density=1240, tensile=50, modulus=3500, tg=60, tm=150, tmMax=180, hdt=55, nozMin=190, nozMax=230, bedMin=20, bedMax=60, moist="low", abr="none", k=0.13, cte=68),
    "PETG":  dict(density=1270, tensile=50, modulus=2100, tg=80, hdt=70, nozMin=220, nozMax=250, bedMin=70, bedMax=85, moist="moderate", abr="none"),
    "ABS":   dict(density=1040, tensile=40, modulus=2200, tg=105, hdt=95, nozMin=230, nozMax=260, bedMin=90, bedMax=110, moist="low", abr="none", k=0.17, cte=90),
    "ASA":   dict(density=1070, tensile=40, modulus=2200, tg=100, hdt=90, nozMin=240, nozMax=270, bedMin=90, bedMax=110, moist="low", abr="none"),
    "TPU":   dict(density=1210, nozMin=200, nozMax=240, bedMin=30, bedMax=60, moist="high", abr="none"),
    "TPE":   dict(nozMin=200, nozMax=240, bedMin=30, bedMax=60, moist="moderate", abr="none"),
    "PCTG":  dict(density=1230, tg=85, nozMin=240, nozMax=270, bedMin=70, bedMax=90, moist="moderate", abr="none"),
    "HIPS":  dict(density=1040, tensile=25, modulus=1900, tg=100, hdt=85, nozMin=230, nozMax=250, bedMin=90, bedMax=110, moist="low", abr="none"),
    "PA6":   dict(density=1140, tm=220, tg=50, nozMin=250, nozMax=270, bedMin=70, bedMax=90, moist="high", abr="none", k=0.25, cte=80),
    "PA66":  dict(density=1140, tm=260, nozMin=270, nozMax=290, bedMin=70, bedMax=90, moist="high", abr="none", k=0.25, cte=80),
    "PA11":  dict(density=1030, tm=189, nozMin=230, nozMax=260, bedMin=60, bedMax=90, moist="high", abr="none"),
    "PA12":  dict(density=1010, tm=178, nozMin=240, nozMax=260, bedMin=60, bedMax=90, moist="moderate", abr="none"),
    "PAcopo": dict(density=1100, nozMin=230, nozMax=260, bedMin=60, bedMax=90, moist="high", abr="none"),
    "PC":    dict(density=1200, tensile=60, modulus=2300, nu=0.37, tg=147, nozMin=260, nozMax=310, bedMin=100, bedMax=120, moist="high", abr="none", k=0.20, cte=65),
    "PCABS": dict(density=1100, nozMin=250, nozMax=280, bedMin=90, bedMax=110, moist="moderate", abr="none"),
    "POM":   dict(density=1410, tensile=65, modulus=2800, tm=165, tmMax=175, moist="low", abr="none", k=0.31, cte=110),
    "PP":    dict(density=900, tensile=30, modulus=1300, tm=160, tmMax=165, nozMin=220, nozMax=250, bedMin=80, bedMax=100, moist="low", abr="none"),
    "HDPE":  dict(density=950, tensile=25, modulus=1000, tm=130, moist="low", abr="none"),
    "LDPE":  dict(density=920, tensile=10, modulus=200, tm=105, tmMax=115, moist="low", abr="none"),
    "PMMA":  dict(density=1180, tensile=70, modulus=3000, tg=105, moist="moderate", abr="none", k=0.19, cte=70),
    "PBT":   dict(density=1300, tensile=55, modulus=2500, tg=50, tm=225, moist="low", abr="none"),
    "PPS":   dict(density=1350, tensile=85, modulus=3500, tg=90, tm=280, moist="low", abr="none", k=0.30, cte=50),
    "PPSU":  dict(density=1290, tensile=70, modulus=2340, tg=220, moist="moderate", abr="none"),
    "PSU":   dict(density=1240, tensile=70, modulus=2480, tg=185, moist="moderate", abr="none", k=0.26, cte=56),
    "ULTEM9085": dict(density=1340, tensile=69, modulus=2200, tg=186, moist="moderate", abr="none"),
    "ULTEM1010": dict(density=1270, tensile=81, modulus=2700, tg=217, moist="moderate", abr="none", k=0.22, cte=56),
    "PEEK":  dict(density=1300, tensile=100, modulus=3600, tg=143, tm=343, moist="moderate", abr="none", k=0.25, cte=47),
    "PEKK":  dict(density=1300, tg=162, tm=305, moist="moderate", abr="none"),
    "PVDF":  dict(density=1780, tensile=45, modulus=2000, tg=-35, tm=170, moist="low", abr="none", k=0.19, cte=120),
    "PVA":   dict(density=1230, nozMin=190, nozMax=220, bedMin=45, bedMax=60, moist="high", abr="none"),
    "BVOH":  dict(nozMin=190, nozMax=220, bedMin=45, bedMax=60, moist="high", abr="none"),
}

# Display data: (id, display name, family label, grade, base key, overrides, note)
# Filled-grade entries keep only polymer-fixed properties; strength/modulus is dropped unless overridden.
ROWS = []


def add(slug, name, family, grade, base, note="", drop=(), **over):
    ROWS.append((slug, name, family, grade, base, dict(over), note, tuple(drop)))


MECH = ("tensile", "modulus", "nu", "elong", "hdt", "k", "cte")   # vendor-dependent for variants and composites
VARIANT = "Grade-level properties inherit the base polymer's representative values; vendor-specific values differ."

# --- Standard thermoplastics -------------------------------------------------------------------------------
for g, extra in (("Standard", ""), ("PLA+", " Toughened/impact-modified variants are common."), ("PLA Pro", ""), ("Matte", ""), ("Silk", " Additives alter flow and strength."), ("High-Speed", " Formulated for high volumetric flow."), ("Tough", " Impact-modified.")):
    add("pla-" + g.lower().replace("+", "plus").replace(" ", "-"), f"PLA - {g}", "PLA", g, "PLA", VARIANT + extra, drop=MECH if g != "Standard" else ())
for g in ("Standard", "High-Speed", "Matte", "Translucent"):
    add("petg-" + g.lower(), f"PETG - {g}", "PETG", g, "PETG", VARIANT if g != "Standard" else "", drop=MECH if g != "Standard" else ())
add("abs-standard", "ABS - Standard", "ABS", "Standard", "ABS")
add("abs-plus", "ABS+ ", "ABS", "ABS+", "ABS", VARIANT, drop=MECH)
add("asa-standard", "ASA - Standard", "ASA", "Standard", "ASA")
for shore in (70, 75, 80, 85, 90, 95, 98):
    add(f"tpu-{shore}a", f"TPU {shore}A", "TPU (flexible)", f"{shore}A", "TPU",
        "Shore A hardness is the grade definition. Tensile strength, elongation and modulus vary strongly by vendor and are left unspecified.", shoreA=shore)
add("tpu-high-speed", "TPU - High-Speed", "TPU (flexible)", "High-Speed", "TPU", "Typically a Shore ~95A class; hardness varies by vendor and is left unspecified.")
add("tpu-ams", "TPU - AMS-compatible (rigid class)", "TPU (flexible)", "AMS-compatible", "TPU",
    "Feeder-compatible TPUs are firm grades, typically about Shore 68D (vendor-specific; confirm with the datasheet).", shoreD=68)
add("tpe-flexible", "TPE - Flexible", "TPE (flexible)", "Flexible TPE", "TPE", "Generic thermoplastic elastomer; hardness and density vary widely and are unspecified.")
add("tpe-sebs", "TPE - SEBS-based", "TPE (flexible)", "SEBS-based", "TPE", "Styrenic block copolymer elastomer; hardness and density vary by vendor and are unspecified.")
add("pctg-standard", "PCTG - Standard", "PCTG", "Standard", "PCTG")
add("pctg-impact", "PCTG - Impact-modified", "PCTG", "Impact-modified", "PCTG", VARIANT)
add("hips-standard", "HIPS - Standard", "HIPS", "Standard", "HIPS")
add("hips-support", "HIPS - Support grade (soluble in d-limonene)", "Support material", "Support-grade HIPS", "HIPS", "Used as dissolvable support for ABS and ASA.", drop=MECH)

# --- Engineering thermoplastics ----------------------------------------------------------------------------
add("pa6", "PA6 (Nylon 6)", "Polyamide (Nylon)", "PA6", "PA6", "Properties depend strongly on moisture; mechanical values are unspecified.")
add("pa66", "PA66 (Nylon 66)", "Polyamide (Nylon)", "PA66", "PA66", "Properties depend strongly on moisture; mechanical values are unspecified.")
add("pa11", "PA11 (Nylon 11)", "Polyamide (Nylon)", "PA11", "PA11", "Bio-based polyamide.")
add("pa12", "PA12 (Nylon 12)", "Polyamide (Nylon)", "PA12", "PA12")
add("pa-copolymer", "PA copolymer (Nylon 6/66 or 6/12 type)", "Polyamide (Nylon)", "Copolymer", "PAcopo", "Copolyamides vary widely; only a typical density and processing window are given.")
add("pc", "PC (Polycarbonate)", "Polycarbonate (PC)", "PC", "PC")
add("pc-abs", "PC/ABS blend", "Polycarbonate (PC)", "PC/ABS blend", "PCABS", "Blend ratio varies by vendor.")
add("pom", "POM (Acetal)", "POM (Acetal)", "POM", "POM")
add("pp", "PP (Polypropylene)", "Polyolefin", "PP", "PP")
add("hdpe", "HDPE", "Polyolefin", "HDPE", "HDPE")
add("ldpe", "LDPE", "Polyolefin", "LDPE", "LDPE")
add("pmma", "PMMA (Acrylic)", "PMMA (Acrylic)", "PMMA", "PMMA")
add("pbt", "PBT", "Polyester (engineering)", "PBT", "PBT")
add("pps", "PPS", "High-performance polymer", "PPS", "PPS", "Semicrystalline; processing requires a hot-end and heated chamber suited to PPS.")
add("ppsu", "PPSU", "High-performance polymer", "PPSU", "PPSU")
add("psu", "PSU", "High-performance polymer", "PSU", "PSU")
add("ultem-9085", "PEI / ULTEM 9085", "High-performance polymer", "ULTEM 9085", "ULTEM9085",
    "Stratasys-class XZ printed values (tensile ~69 MPa, E ~2.2 GPa); orientation dependent.", manufacturer="Stratasys", product="ULTEM 9085 resin")
add("ultem-1010", "PEI / ULTEM 1010", "High-performance polymer", "ULTEM 1010", "ULTEM1010",
    "Printed XZ-class values; orientation dependent.", manufacturer="Stratasys", product="ULTEM 1010 resin")
add("peek", "PEEK", "High-performance polymer", "PEEK", "PEEK", "Neat-polymer typical values; printed parts are lower and process dependent.")
add("pekk", "PEKK", "High-performance polymer", "PEKK", "PEKK")
add("pvdf", "PVDF", "High-performance polymer", "PVDF", "PVDF")
add("pet", "PET", "Polyester (engineering)", "PET", "PETG", "Crystallizable PET; processing differs from PETG. Only polymer-class values are inherited, thermal properties are unspecified.", drop=MECH + ("tg", "hdt", "nozMin", "nozMax", "bedMin", "bedMax"), density=1350)
add("pla-ht", "PLA - High-temperature (annealable)", "PLA", "High-temperature", "PLA", "Crystallizing PLA; HDT after annealing is vendor specific.", drop=MECH + ("hdt",))
add("tpc", "TPC (thermoplastic copolyester elastomer)", "TPE (flexible)", "TPC", "TPE", "Hardness is vendor specific.")
add("pvb", "PVB (polishable)", "Specialty", "PVB", "PLA", "Polishable with isopropanol; only the processing window is given.", drop=MECH + ("density", "tg", "tm", "tmMax", "nozMin", "nozMax", "bedMin", "bedMax"), nozMin=190, nozMax=210, bedMin=50, bedMax=70)

# Reinforced grades of engineering resins
add("pa6-cf", "PA6-CF (Nylon 6, carbon fiber)", "Composite - carbon fiber", "PA6-CF", "PA6", VARIANT, drop=MECH, density=1200, abr="high")
add("pa12-cf", "PA12-CF (Nylon 12, carbon fiber)", "Composite - carbon fiber", "PA12-CF", "PA12", VARIANT, drop=MECH, density=1060, abr="high")
add("pa6-gf", "PA6-GF (Nylon 6, glass fiber)", "Composite - glass fiber", "PA6-GF", "PA6", VARIANT, drop=MECH, density=1360, abr="high")

# --- Reinforced and composite ------------------------------------------------------------------------------
CF = (("pla-cf", "PLA-CF", "PLA", "PLA", 1300), ("petg-cf", "PETG-CF", "PETG", "PETG", 1300), ("abs-cf", "ABS-CF", "ABS", "ABS", 1100),
      ("asa-cf", "ASA-CF", "ASA", "ASA", 1120), ("pa-cf", "PA-CF (Nylon, carbon fiber)", "Polyamide (Nylon)", "PA6", 1200), ("pc-cf", "PC-CF", "PC", "PC", 1200),
      ("pps-cf", "PPS-CF", "PPS", "PPS", 1450), ("peek-cf", "PEEK-CF", "PEEK", "PEEK", 1400))
for slug, name, matrix, base, density in CF:
    add(slug, name, "Composite - carbon fiber", f"{matrix} + carbon fiber", base, VARIANT + " Chopped fiber: highly anisotropic and abrasive.", drop=MECH, density=density, abr="high")
GF = (("petg-gf", "PETG-GF", "PETG", "PETG", 1350), ("abs-gf", "ABS-GF", "ABS", "ABS", 1150), ("asa-gf", "ASA-GF", "ASA", "ASA", 1200),
      ("pa-gf", "PA-GF (Nylon, glass fiber)", "Polyamide (Nylon)", "PA6", 1360), ("pp-gf", "PP-GF", "PP", "PP", 1100), ("pbt-gf", "PBT-GF", "PBT", "PBT", 1500))
for slug, name, matrix, base, density in GF:
    add(slug, name, "Composite - glass fiber", f"{matrix} + glass fiber", base, VARIANT + " Glass fiber is abrasive.", drop=MECH, density=density, abr="high")
add("pla-wood", "PLA-Wood", "Composite - filled PLA", "Wood-filled", "PLA", VARIANT + " Wood fill content varies; density unspecified.", drop=MECH + ("density", "tm", "tmMax"), abr="low", nozMax=220)
for metal in ("Copper", "Bronze", "Iron", "Steel"):
    add(f"pla-{metal.lower()}", f"PLA-{metal}", "Composite - filled PLA", f"{metal}-filled", "PLA", VARIANT + " Metal content and density vary by vendor and are unspecified.", drop=MECH + ("density", "tm", "tmMax"), abr="high")
for mineral in ("Marble", "Stone"):
    add(f"pla-{mineral.lower()}", f"PLA-{mineral}", "Composite - filled PLA", f"{mineral}-filled", "PLA", VARIANT + " Filler content varies; density unspecified.", drop=MECH + ("density", "tm", "tmMax"), abr="moderate")
add("lw-pla", "LW-PLA (lightweight foaming)", "Composite - lightweight foaming", "LW-PLA", "PLA", "Foaming filament: density depends on temperature and flow and is unspecified.", drop=MECH + ("density",))
add("lw-asa", "LW-ASA (lightweight foaming)", "Composite - lightweight foaming", "LW-ASA", "ASA", "Foaming filament: density depends on temperature and flow and is unspecified.", drop=MECH + ("density",))
add("conductive-pla", "Conductive PLA", "Composite - conductive / ESD", "Conductive", "PLA", "Carbon-loaded; resistivity varies by vendor and is not stored.", drop=MECH + ("density",), abr="moderate")
add("conductive-tpu", "Conductive TPU", "Composite - conductive / ESD", "Conductive", "TPU", "Carbon-loaded; resistivity varies by vendor and is not stored.", abr="moderate")
add("esd-petg", "ESD PETG", "Composite - conductive / ESD", "ESD", "PETG", VARIANT, drop=MECH + ("density",), abr="moderate")
add("esd-abs", "ESD ABS", "Composite - conductive / ESD", "ESD", "ABS", VARIANT, drop=MECH + ("density",), abr="moderate")
add("esd-pa", "ESD PA (Nylon)", "Composite - conductive / ESD", "ESD", "PA6", VARIANT, drop=MECH + ("density",), abr="moderate")
add("fr-abs", "FR-ABS (flame retardant)", "Composite - flame retardant", "FR", "ABS", VARIANT + " Flame-rating (UL 94) is vendor specific and not stored.", drop=MECH + ("density",))
add("fr-pc", "FR-PC (flame retardant)", "Composite - flame retardant", "FR", "PC", VARIANT + " Flame-rating (UL 94) is vendor specific and not stored.", drop=MECH + ("density",))
add("fr-pa", "FR-PA (Nylon, flame retardant)", "Composite - flame retardant", "FR", "PA6", VARIANT + " Flame-rating (UL 94) is vendor specific and not stored.", drop=MECH + ("density",))

# --- Support materials -------------------------------------------------------------------------------------
add("pva", "PVA (water-soluble support)", "Support material", "PVA", "PVA", "Strongly hygroscopic; store dry.")
add("bvoh", "BVOH (water-soluble support)", "Support material", "BVOH", "BVOH", "Strongly hygroscopic; store dry.")
add("support-pla", "PLA support (dedicated)", "Support material", "PLA support", "PLA", "Dedicated release-layer filament; only the PLA processing window is inherited.", drop=MECH + ("density", "tm", "tmMax", "tg"))
add("support-petg", "PETG support (dedicated)", "Support material", "PETG support", "PETG", "Dedicated release-layer filament.", drop=MECH + ("density",))
add("support-pa", "PA support (dedicated)", "Support material", "PA support", "PA6", "Dedicated release-layer filament for nylon.", drop=MECH + ("density", "tm", "tg"))
add("support-ht", "High-temperature support (soluble or breakaway)", "Support material", "High-temperature", "PVA", "Generic class for PEI/PEEK/PPSU support; temperatures are vendor specific.", drop=("density", "nozMin", "nozMax", "bedMin", "bedMax"))

# --- Specialty ---------------------------------------------------------------------------------------------
for fam, base, label in (("PLA", "PLA", "PLA"), ("PETG", "PETG", "PETG")):
    for slug, grade, extra, abr in (("glow", "Glow-in-the-dark", "Phosphor fill is abrasive.", "high"), ("glitter", "Glitter", "", "low"), ("translucent", "Translucent", "", None), ("transparent", "Transparent", "", None)):
        if fam == "PETG" and slug == "translucent": continue   # PETG translucent exists under standard thermoplastics
        add(f"{base.lower()}-{slug}", f"{label} - {grade}", "Specialty", f"{label} {grade.lower()}", base, VARIANT + (" " + extra if extra else ""), drop=MECH, **({"abr": abr} if abr else {}))
add("pla-thermochromic", "PLA - Thermochromic (colour change)", "Specialty", "Thermochromic", "PLA", VARIANT, drop=MECH)
add("pla-photochromic", "PLA - Photochromic (UV colour change)", "Specialty", "Photochromic", "PLA", VARIANT, drop=MECH)
add("pla-multicolor", "PLA - Multicolor / coextruded", "Specialty", "Multicolor", "PLA", VARIANT, drop=MECH)
add("pla-magnetic", "PLA - Magnetic (iron-filled)", "Composite - filled PLA", "Magnetic iron-filled", "PLA", VARIANT + " Iron content and density vary by vendor and are unspecified.", drop=MECH + ("density", "tm", "tmMax"), abr="high")
add("polymer-ceramic", "Ceramic-filled polymer filament", "Specialty", "Ceramic-filled", "PLA", "Generic class: matrix polymer and filler content vary and are unspecified; only abrasiveness is given.", drop=tuple(BASE["PLA"].keys()) , abr="high")
add("soluble-generic", "Specialty soluble polymer (generic)", "Support material", "Soluble polymer", "PVA", "Generic class for other soluble support polymers; solvent and temperatures are vendor specific.", drop=tuple(BASE["PVA"].keys()), moist="high")


def convert(row):
    slug, name, family, grade, base, over, note, drop = row
    data = {k: v for k, v in BASE[base].items() if k not in drop}
    data.update(over)
    manufacturer = data.pop("manufacturer", "")
    product = data.pop("product", "")
    moist = data.pop("moist", "")
    abr = data.pop("abr", "")
    properties = {PROPERTY_NAME[k]: {"value": v, "unit": UNITS[k]} for k, v in data.items() if k in PROPERTY_NAME}
    notes = [
        "Material identity only: not a printer profile, filament colour or spool product.",
        "Representative reference values, not manufacturer-certified; unspecified properties are intentionally blank, not zero.",
        "Heat-deflection temperatures are typical values; test load varies by source.",
    ]
    if note:
        notes.append(note)
    entry = {
        "id": PREFIX + slug, "name": name.strip(), "revision": 1, "model": "referenceOnly",
        "family": family, "specification": base, "condition": "FDM/FFF filament class", "source": SOURCE,
        "note": " ".join(notes), "properties": properties, "grade": grade, "dataStatus": "reference",
    }
    if manufacturer: entry["manufacturer"] = manufacturer
    if product: entry["product"] = product
    if moist: entry["moistureSensitivity"] = moist
    if abr: entry["abrasiveness"] = abr
    return entry


def main():
    catalog = json.loads(CATALOG.read_text(encoding="utf-8"))
    kept = [m for m in catalog["materials"] if not m["id"].startswith(PREFIX)]
    entries = [convert(r) for r in ROWS]
    ids = [e["id"] for e in entries]
    assert len(ids) == len(set(ids)), "duplicate ids"
    catalog["materials"] = kept + entries
    catalog["materialSchemaVersion"] = 4
    CATALOG.write_text(json.dumps(catalog, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"{len(entries)} FDM/FFF entries generated; catalog now has {len(catalog['materials'])} materials and {len(catalog['stocks'])} stock definitions")


if __name__ == "__main__":
    main()
