/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
int main(void) {
    volatile unsigned long value = 0;
    for (;;) { ++value; }
}
