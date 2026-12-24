# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check fixed lunar phases without depending on the current system clock."""


def cases(folder):
    return [
        ("pom 1998011217", 0, "1998 Jan 12 17:00:00", "The Moon", "Full\n"),
        ("pom 2003010220", 0, "2003 Jan", "The Moon", "New\n"),
        ("pom 2003023100", 1, "illegal time format"),
        ("caesar 13 Hello XOS", 0, "Uryyb KBF"),
        ("caesar 13 Uryyb KBF", 0, "Hello XOS"),
        ("caesar bad XOS", 1, "bad rotation value"),
    ]
