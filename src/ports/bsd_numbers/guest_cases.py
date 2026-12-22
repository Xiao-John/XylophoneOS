# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Factorization, prime range boundaries and spoken numbers."""


def cases(folder):
    return [
        ("factor 123456789", 0, "123456789: 3 3 3607 3803"),
        ("factor 4294967296", 1, "maximum value is 4294967295"),
        ("primes 65521 65548", 0, "65521\n65537\n65539\n65543"),
        ("primes 42 10", 1, "start value must be less than stop value"),
        ("number -l 1234", 0, "one thousand two hundred thirty-four"),
        ("number abc", 1, "illegal number: abc"),
    ]
