# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Exercise both directions, scoring and invalid quiz requests."""


def fixtures(folder):
    return {
        "quiz_reverse.txt": b"c\nd\ne\nf\ng\na\nB",
        "quiz_retry.txt": b"6\n3\n\nfive\n6\n",
    }


def cases(folder):
    return [
        ("quiz", 0, "Subjects:", "shape sides", "note solfege"),
        ("quiz -a /usr/share/bsd_quiz/quiz_answers.txt shape sides", 0,
         "triangle?", "Right!", "hexagon?", "Rights 4, wrongs 0, score 100%"),
        (f"quiz -a {folder}/quiz_reverse.txt solfege note", 0,
         "do?", "si?", "Rights 7, wrongs 0, score 100%"),
        (f"quiz -a {folder}/quiz_retry.txt shape sides", 0,
         "What?", "quadrilateral?", "Rights 3, wrongs 1, extra guesses 1, score 60%"),
        ("quiz note sides", 1, "invalid categories"),
        ("quiz -a /quiz_missing.txt shape sides", 1, "quiz_missing.txt"),
        ("quiz -t -a /quiz_missing.txt shape sides", 1, "quiz [-t | -a answers]"),
    ]
