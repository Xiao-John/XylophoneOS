# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Join sorted records and exercise topological ordering and invalid inputs."""


def cases(folder):
    data = "/usr/share/sbase_tables"
    items = data + "/items.txt"
    sold = data + "/sold.txt"
    return [
        (f"paste -d , {items} {sold}", 0, "1 milk,1 12\n10 tea,2 4\n2 plum,3 9\n"),
        (f"paste -s -d , {items}", 0, "1 milk,10 tea,2 plum"),
        (f"paste -d , {items} /missing.txt", 1, "fopen /missing.txt:"),
        (f"join {items} {sold}", 0, "1 milk 12\n2 plum 4\n"),
        (f"join -v 2 {items} {sold}", 0, "3 9\n"),
        (f"join -1 0 {items} {sold}", 1, "strtonum 0: too small"),
        (f"tsort {data}/steps.txt", 0, "compile\nlink\ntest\nship\n"),
        (f"tsort {data}/cycle.txt", 1, "loop detected between mix and bake", "bake\nmix\n"),
        ("tsort /missing.txt", 2, "fopen /missing.txt:"),
    ]
