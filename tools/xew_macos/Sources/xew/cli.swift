// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

let usage = """
usage: xew [run]                         start or create the default instance
       xew validate                      check the existing default instance
       xew ping | query                  check the guest or show its capabilities
       xew exec <name> [arg ...]         run /xew/<name> and return its exit status
       xew import <local_file> <name>    write /xew/<name> (up to 60 KiB)
       xew export <name> <new_file>      read /xew/<name> (up to 60 KiB)
       xew init <efi_variables> <machine_id>
       xew validate <efi_esp> <efi_variables> <machine_id> <work_disk>
       xew run <efi_esp> <efi_variables> <machine_id> <work_disk>
"""

func diagnostic(_ message: String) {
    FileHandle.standardError.write(Data("xew: \(message)\n".utf8))
}

struct xew_error: Error {
    let message: String
    let status: Int32
    init(_ message: String, _ status: Int32 = 1) {
        self.message = message
        self.status = status
    }
}

func error_summary(_ error: Error) -> String {
    let original = error as NSError
    return "domain=\(original.domain) code=\(original.code)"
}
