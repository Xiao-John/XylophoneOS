// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

let usage = """
usage: xew                               attach to a running VM or boot Xsh
       xew run                           boot an exclusive interactive VM
       xew attach                        join resident Xsh, Ctrl-] to detach
       xew validate                      check the existing default instance
       xew start | serve                 start a background or foreground command VM
       xew status | pause | resume       inspect or suspend a resident command VM
       xew memory [MiB]                  inspect or resize resident guest RAM
       xew last-exit                     read the last managed VM exit record
       xew stop [--force]                sync and stop, or explicitly force a stop
       xew ping | query                  check the guest or show its capabilities
       xew exec [-i] [--] <name> [arg ...]  run /xew/<name>, -i reads up to 60 KiB of stdin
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

// Only XEW's own lifecycle record permits replacement. An export always
// yields to a concurrent creator, including a new symlink.
func publish_private(_ data: Data, to target: URL, replacing: Bool = false) throws {
    let tmp = target.deletingLastPathComponent().appendingPathComponent(".xew-\(UUID().uuidString)")
    let fd = open(tmp.path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0o600)
    guard fd >= 0 else { throw xew_error("disk_io cannot stage file errno=\(errno)") }
    var published = false
    defer { if !published { _ = unlink(tmp.path) } }
    do {
        let file = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        try file.write(contentsOf: data)
        try file.synchronize()
        try file.close()
    } catch { throw xew_error("disk_io write failed \(error_summary(error))") }
    guard renamex_np(tmp.path, target.path, replacing ? 0 : UInt32(RENAME_EXCL)) == 0 else {
        throw xew_error("disk_io cannot publish file errno=\(errno)")
    }
    published = true
}
