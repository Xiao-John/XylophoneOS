// SPDX-License-Identifier: LicenseRef-MITNC-1.0
// Convert semitone offsets into frequencies for one octave of a major scale.
var note_names = ["C", "D", "E", "F", "G", "A", "B", "C"];
var semitones = [-9, -7, -5, -4, -2, 0, 2, 3];
var scale = semitones.map(function (offset, i) {
    var hz = Math.round(440 * Math.pow(2, offset / 12));
    return note_names[i] + (i === 7 ? 5 : 4) + "=" + hz;
});
print(scale.join(" ") + " Hz");
