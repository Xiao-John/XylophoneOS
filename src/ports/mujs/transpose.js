// SPDX-License-Identifier: LicenseRef-MITNC-1.0
var notes = "C C# D D# E F F# G G# A A# B".split(" ");
var offset = Number(scriptArgs[0]);
if (scriptArgs.length < 2 || !isFinite(offset) || Math.floor(offset) !== offset) {
    print("usage: transpose.js semitones note ...");
    quit(2);
}
var result = [];
for (var i = 1; i < scriptArgs.length; i++) {
    var pitch = notes.indexOf(scriptArgs[i]);
    if (pitch < 0) {
        print("unknown note: " + scriptArgs[i]);
        quit(2);
    }
    result.push(notes[(pitch + offset % 12 + 12) % 12]);
}
print(result.join(" "));
