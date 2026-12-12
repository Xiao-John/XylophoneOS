-- SPDX-License-Identifier: Apache-2.0
-- Run in a scratch database. Repeated runs leave existing rows intact.
.bail on
.mode list
BEGIN;
CREATE TABLE IF NOT EXISTS notes (pitch TEXT PRIMARY KEY, hz INTEGER NOT NULL);
INSERT OR IGNORE INTO notes VALUES ('A4', 440), ('C5', 523), ('E5', 659);
COMMIT;
SELECT pitch, hz FROM notes ORDER BY hz;
