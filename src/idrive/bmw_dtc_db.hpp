/* SPDX-License-Identifier: GPL-3.0-only
 * bmw_dtc_db.hpp - Offline BMW F-series N47/N57 DDE + ZF 8HP EGS DTC database (EN + ET).
 */
#ifndef NBT_DS_BMW_DTC_DB_HPP
#define NBT_DS_BMW_DTC_DB_HPP

#include <stdint.h>

namespace ds_dtc {

struct Entry {
    uint32_t code;
    const char* en;
    const char* et;
};

static const Entry kDb[] = {
    /* DDE (0x12) - Turbo / Boost / Air */
    { 0x244C00, "BOOST PRESS TOO LOW",     "TURBOROHK LIIGA MADAL" },
    { 0x244D00, "BOOST PRESS TOO HIGH",    "TURBOROHK LIIGA KORGE" },
    { 0x25D400, "BOOST PRESS SENSOR",      "TURBOROHU ANDUR" },
    { 0x252400, "CHARGE AIR TEMP SENSOR",  "LAADIMISOHU TEMP ANDUR" },
    { 0x24CE00, "MAF AIR MASS SENSOR",     "OHUKULULUGEJA MAF" },
    { 0x24CF00, "AIR MASS PLAUSIBILITY",   "OHUKOGUSE SOBIVUSVIGA" },
    { 0x290900, "AIR MASS TOO HIGH",       "OHUKOGUS LIIGA SUUR" },
    { 0x290B00, "AIR MASS TOO LOW",        "OHUKOGUS LIIGA VAIKE" },
    { 0x28A000, "INTAKE AIR LEAK",         "SISSEVOLU OHULEKE" },
    { 0x257E00, "SWIRL FLAP ACTUATOR",     "POORISKLAPI AJAM" },
    { 0x257F00, "SWIRL FLAP STUCK",        "POORISKLAPP KINNI" },
    { 0x24A000, "TURBO ACTUATOR POS",      "TURBO AJAMI ASEND" },

    /* DDE (0x12) - DPF / Exhaust / EGR / SCR */
    { 0x244800, "DPF LIMITED LIFE",        "DPF ELUIGA LOPPEMAS" },
    { 0x245700, "DPF HEAVILY CLOGGED",     "DPF TUGEVALT UMMIS" },
    { 0x245800, "DPF REGEN TOO FREQUENT",  "DPF REGEN LIIGA SAGE" },
    { 0x245C00, "DPF BACKPRESS SENSOR",    "DPF VASTUROHU ANDUR" },
    { 0x24A800, "EXHAUST TEMP SENSOR",     "HEITGAASI TEMP ANDUR" },
    { 0x24B000, "DPF TEMP SENSOR",         "DPF TEMP ANDUR" },
    { 0x255B00, "EGR VALVE STUCK",         "EGR KLAPP KINNI" },
    { 0x255C00, "EGR ACTUATOR POS",        "EGR KLAPI ASEND" },
    { 0x272E00, "EGR COOLER BYPASS",       "EGR JAHUTI KLAPP" },
    { 0x240500, "EGR AIR MASS LOW",        "EGR OHUKOGUS MADAL" },
    { 0x250600, "O2 LAMBDA SENSOR",        "LAMBDA ANDUR" },
    { 0x26F500, "NOX SENSOR / SCR",        "NOX ANDUR / SCR" },

    /* DDE (0x12) - Fuel / Rail / Injectors */
    { 0x249300, "RAIL PRESS TOO LOW",      "KUTUSEROHK LIIGA MADAL" },
    { 0x249200, "RAIL PRESS TOO HIGH",     "KUTUSEROHK LIIGA KORGE" },
    { 0x258300, "RAIL PRESS SENSOR",       "KUTUSEROHU ANDUR" },
    { 0x26CF00, "FUEL PUMP PRESSURE",      "KUTUSEPUMBA ROHK" },
    { 0x247500, "INJECTOR CYL 1",          "PIHUSTI SIL 1 VIGA" },
    { 0x247600, "INJECTOR CYL 2",          "PIHUSTI SIL 2 VIGA" },
    { 0x247700, "INJECTOR CYL 3",          "PIHUSTI SIL 3 VIGA" },
    { 0x247800, "INJECTOR CYL 4",          "PIHUSTI SIL 4 VIGA" },
    { 0x247900, "INJECTOR CYL 5",          "PIHUSTI SIL 5 VIGA" },
    { 0x247A00, "INJECTOR CYL 6",          "PIHUSTI SIL 6 VIGA" },

    /* DDE (0x12) - Glow Plugs / Sensors / Battery */
    { 0x240E00, "GLOW PLUG CYL 1",         "EELSOOJENDUSK. SIL 1" },
    { 0x240F00, "GLOW PLUG CYL 2",         "EELSOOJENDUSK. SIL 2" },
    { 0x241000, "GLOW PLUG CYL 3",         "EELSOOJENDUSK. SIL 3" },
    { 0x241100, "GLOW PLUG CYL 4",         "EELSOOJENDUSK. SIL 4" },
    { 0x241200, "GLOW PLUG CYL 5",         "EELSOOJENDUSK. SIL 5" },
    { 0x241300, "GLOW PLUG CYL 6",         "EELSOOJENDUSK. SIL 6" },
    { 0x25C800, "GLOW PLUG MODULE",        "EELSOOJENDUSPLOKK" },
    { 0x26D300, "COOLANT TEMP SENSOR",     "JAHUTUSVEDELIKU ANDUR" },
    { 0x25D800, "THERMOSTAT STUCK",        "TERMOSTAAT KINNI" },
    { 0x25E000, "OIL LEVEL SENSOR",        "OLITASEME ANDUR" },
    { 0x25E400, "OIL PRESSURE LOW",        "OLIROHK MADAL" },
    { 0x262000, "IBS BATTERY SENSOR",      "IBS AKUANDUR" },
    { 0x262100, "ALTERNATOR / LIN BUS",    "GENERAATOR / LIN SIDE" },
    { 0x26C400, "CRANKSHAFT SENSOR",       "VANDAVOLLI ANDUR" },
    { 0x26C500, "CAMSHAFT SENSOR",         "NUKKVOLLI ANDUR" },

    /* EGS (0x18) - ZF 8HP Transmission */
    { 0x420311, "GEARBOX OIL WEAR",        "KAIGUKASTI OLI KULUM" },
    { 0x420321, "CLUTCH A SLIP/ADAPT",     "SIDUR A LIBISEMINE" },
    { 0x420331, "CLUTCH B SLIP/ADAPT",     "SIDUR B LIBISEMINE" },
    { 0x420341, "CLUTCH C SLIP/ADAPT",     "SIDUR C LIBISEMINE" },
    { 0x420351, "CLUTCH D SLIP/ADAPT",     "SIDUR D LIBISEMINE" },
    { 0x420361, "CLUTCH E SLIP/ADAPT",     "SIDUR E LIBISEMINE" },
    { 0x420106, "GEAR RATIO MONITOR",      "ULEKANDE SUHTE VIGA" },
    { 0x420641, "TORQUE CONV LOCKUP",      "TURBIINI LUKUSTUS" },
    { 0x4209A4, "EGS OIL TEMP HIGH",       "KASTI OLI LIIGA KUUM" },
    { 0x421342, "EGS VOLTAGE LOW",         "KASTI PINGE MADAL" },
    { 0xCF2101, "CAN MSG FROM DDE",        "CAN SIDE DDE-GA" },
    { 0xCF2401, "CAN MSG FROM DSC",        "CAN SIDE DSC-GA" },
};

static inline const char* lookup(uint32_t code, bool et) {
    uint32_t c = code & 0xFFFFFFu;
    for (unsigned i = 0; i < sizeof(kDb) / sizeof(kDb[0]); ++i) {
        if (kDb[i].code == c) return et ? kDb[i].et : kDb[i].en;
    }
    /* Prefix-based fallback by BMW subsystem */
    uint8_t hi = (uint8_t)((c >> 16) & 0xFFu);
    if (hi == 0x42) return et ? "ZF 8HP KAIGUKASTI VIGA" : "ZF 8HP GEARBOX FAULT";
    if (hi == 0xCF || hi == 0xCD) return et ? "CAN SIINI SIDEVIGA" : "CAN BUS COMM FAULT";
    if (hi >= 0x24 && hi <= 0x2C) return et ? "DDE MOOTORI VEAKOOD" : "DDE ENGINE FAULT";
    return et ? "TUNDMATU BMW VEAKOOD" : "UNKNOWN BMW DTC";
}

} // namespace ds_dtc

#endif
