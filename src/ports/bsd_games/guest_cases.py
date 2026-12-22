# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise the four BSD text toys with command arguments and real files."""


def cases(folder):
    words = "/usr/share/bsd_games/words.txt"
    return [
        ("morse -s SOS", 0, "...\n ---\n ...", "...-.-"),
        ("morse -d -- ... --- ...", 0, "SOS\n"),
        ("morse -z", 1, "usage: morse"),
        ("ppt XOS", 0, "| o oo.   |\n| o  o.ooo|\n| o o . oo|"),
        ("ppt -d /usr/share/bsd_games/tape.txt", 0, "XOS\n"),
        ("ppt -d /missing.txt", 1, "/missing.txt:"),
        (f"bcd -f {words}", 0, "/HELLO, XOS!", "/THIS IS A TEST."),
        ("bcd -f /missing.txt", 1, "/missing.txt:"),
        (f"pig {words}", 0, "Ellohay, OSXAY!\nIsthay isway away esttay."),
        ("pig /missing.txt", 1, "/missing.txt:"),
    ]
