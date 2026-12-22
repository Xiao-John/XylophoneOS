# SPDX-License-Identifier: LicenseRef-MITNC-1.0
NR == 1 { next }
NF != 3 { print "Expected three columns on row", NR; bad = 1; next }
{
    subtotal = $2 * $3
    printf "%s: %d\n", $1, subtotal
    total += subtotal
}
END {
    if (bad) exit 2
    printf "%d items, total %d\n", NR - 1, total
}
