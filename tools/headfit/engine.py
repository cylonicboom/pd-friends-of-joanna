#!/usr/bin/env python3
"""Port of the offset arithmetic in bodyCalculateHeadOffset (src/game/body.c)
as compiled for the PC port.

The port builds with ROMID=ntsc-final by default (CMakeLists.txt:
`set(ROMID "ntsc-final" CACHE ...)` -> `set(VERSION 2)` -> `-DVERSION=2`),
and VERSION_JPN_FINAL is 5 (src/include/versions.h), so every
`#if VERSION >= VERSION_JPN_FINAL` arm is NOT compiled. That means:

  * no HEAD_DARK_* / BODY_DARK_* head-number special case (JPN only);
  * the head-type switch SETS the offset (the JPN arm adjusts it);
  * the early return is: same type and head yoffset == 0.

A jpn-final build (ROMID=jpn-final) would differ; this file does not model it.

Types 0-5 are HEADBODYTYPE_* (src/include/constants.h). 6 and 7 are a
modconfig-only convention (GE male / GE female): neither switch names them,
so as a head they fall to `default:` (0) and as a body they match no case (0).

The function only does anything when the head modeldef's skeleton is
SKEL_HEAD; this port assumes it is.

Python 3.10 stdlib only.
"""
import csv
import os
import sys

DEFAULT, FEMALE, FEMALEGUARD, MAIAN, CASS, MRBLONDE = range(6)
GE_MALE, GE_FEMALE = 6, 7

TYPE_NAMES = {
    0: "DEFAULT",
    1: "FEMALE",
    2: "FEMALEGUARD",
    3: "MAIAN",
    4: "CASS",
    5: "MRBLONDE",
    6: "GE_MALE(modconfig)",
    7: "GE_FEMALE(modconfig)",
}

# switch (g_HeadsAndBodies[headnum].type) -- non-JPN arm, `offset = X`
HEAD_TERM = {DEFAULT: -35, CASS: -20, FEMALEGUARD: -40}   # everything else: 0 (default:)
# switch (g_HeadsAndBodies[bodynum].type) -- no default label, `offset += X`
BODY_TERM = {MAIAN: -30, DEFAULT: 35, CASS: 20, FEMALEGUARD: 40}  # everything else: +0


def pair_term(headtype, bodytype):
    """The if/else-if block after the two switches."""
    if bodytype == FEMALE:
        if headtype in (DEFAULT, MRBLONDE):
            return -10
        if headtype in (CASS, FEMALEGUARD):
            return -5
    elif bodytype == CASS and headtype in (DEFAULT, MRBLONDE):
        return -5
    return 0


def offset(headtype, bodytype, yoffset=0):
    """Return (total, breakdown, early_return).

    breakdown is a list of (label, value) in the order the C applies them.
    early_return True means the C returned before computing anything: no
    vertices or bbox are touched (total is 0).
    Note the C also touches nothing when the computed total is 0
    (`if (offset != 0)`), without returning early.
    """
    if headtype == bodytype and yoffset == 0:
        return 0, [("early_return", 0)], True
    h = HEAD_TERM.get(headtype, 0)
    b = BODY_TERM.get(bodytype, 0)
    p = pair_term(headtype, bodytype)
    # special_term is the head-type x body-type cross adjustment (the
    # if/else-if block after the two switches). The JPN-only
    # HEAD_DARK_*/BODY_DARK_* head-NUMBER special case is not compiled for
    # the port and has no term here.
    breakdown = [
        ("head_term", h),
        ("body_term", b),
        ("special_term", p),
        ("yoffset", yoffset),
    ]
    return h + b + p + yoffset, breakdown, False


def write_pairs(path):
    with open(path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow(["headtype", "headname", "bodytype", "bodyname", "early_return",
                    "head_term", "body_term", "special_term", "total"])
        for ht in range(8):
            for bt in range(8):
                total, bd, early = offset(ht, bt, 0)
                d = dict(bd)
                w.writerow([ht, TYPE_NAMES[ht], bt, TYPE_NAMES[bt], int(early),
                            d.get("head_term", 0), d.get("body_term", 0),
                            d.get("special_term", 0), total])


def _selfcheck():
    assert offset(DEFAULT, FEMALE)[0] == -45, offset(DEFAULT, FEMALE)
    assert offset(GE_FEMALE, FEMALE)[0] == 0 and not offset(GE_FEMALE, FEMALE)[2]
    assert offset(GE_MALE, GE_MALE)[2] is True
    assert offset(GE_MALE, GE_MALE, 5) == (5, offset(GE_MALE, GE_MALE, 5)[1], False)


if __name__ == "__main__":
    _selfcheck()
    out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pairs.csv")
    if len(sys.argv) > 1:
        out = sys.argv[1]
    write_pairs(out)
    print("wrote", out)
