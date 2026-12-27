/* SPDX-License-Identifier: GPL-3.0-only
 * Shared telemetry field presence flags. A zero value is a measurement
 * only if its bit is set. Transport connectivity alone is insufficient.
 */
#ifndef NBT_DS_VALID_HPP
#define NBT_DS_VALID_HPP
namespace ds_valid {
enum Field {
    COOLANT    = 1u << 0,
    OIL        = 1u << 1,
    EXT        = 1u << 2,
    EGS_OIL    = 1u << 3,
    REGEN      = 1u << 4,
    SOOT       = 1u << 5,
    ASH        = 1u << 6,
    DPF_TEMP   = 1u << 7,
    LAST_REGEN = 1u << 8,
    BOOST      = 1u << 9,
    RAIL       = 1u << 10,
    VOLTAGE    = 1u << 11,
    CURRENT    = 1u << 12,
    SOC        = 1u << 13,
    BATT_TEMP  = 1u << 14,
    GEAR       = 1u << 15,
    LOAD       = 1u << 16,
    DIFF       = 1u << 17,
    SOOT_LOAD  = 1u << 18,
    RPM        = 1u << 19,
    IAT        = 1u << 20
};
}
#endif
