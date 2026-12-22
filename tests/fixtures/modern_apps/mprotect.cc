#include <sys/mman.h>
int main(){return mprotect(nullptr,4096,PROT_READ);}
// SPDX-License-Identifier: LicenseRef-MITNC-1.0
