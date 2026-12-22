# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Check text rendering at two sizes and reject bad arguments."""


def cases(folder):
    return [
        ("banner -w 16 XOS", 0, "###\n     #########\n    #         #", "####    ##"),
        ("banner -w 28 O", 0, "#####\n          #############", "####         ####"),
        ("banner -w 0 XOS", 1, "width must be between 1 and 132"),
        ("banner -w 133 XOS", 1, "width must be between 1 and 132"),
        ("banner -w 16 _", 1, "not in my character set"),
    ]
