// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

let usage = """
usage: xew [run]                         start or create the default instance
       xew validate                      check the existing default instance
       xew init <efi_variables> <machine_id>
       xew validate <efi_esp> <efi_variables> <machine_id> <work_disk>
       xew run <efi_esp> <efi_variables> <machine_id> <work_disk>
"""

func diagnostic(_ message: String) {
    FileHandle.standardError.write(Data("xew: \(message)\n".utf8))
}

@main
struct xew_command {
    @MainActor static func main() {
        do {
            let status = try run(Array(CommandLine.arguments.dropFirst()))
            exit(status)
        } catch let failure as xew_error {
            diagnostic(failure.message)
            exit(failure.status)
        } catch {
            diagnostic("virtualization_error \(error_summary(error))")
            exit(1)
        }
    }

    @MainActor static func run(_ arguments: [String]) throws -> Int32 {
        if arguments.count == 1 && ["help", "--help", "-h"].contains(arguments[0]) {
            print(usage)
            return 0
        }
        let command = arguments.first ?? "run"
        var paths = arguments.dropFirst().map { URL(fileURLWithPath: $0) }
        #if !arch(arm64)
        throw xew_error("unsupported_profile Apple Silicon required")
        #else
        if paths.isEmpty && (command == "run" || command == "validate") {
            let instance = try managed_instance()
            if command == "run" { try instance.prepare() }
            paths = instance.paths
        }
        switch (command, paths.count) {
        case ("init", 2):
            try initialize_identity(variables: paths[0], identifier: paths[1])
            print("xew: instance identity initialized")
            return 0
        case ("run", 4), ("validate", 4):
            let files = try instance_files(paths)
            defer { withExtendedLifetime(files) {} }
            let config = try files.configuration()
            try config.validate()
            if command == "validate" {
                print("xew: configuration valid profile=\(profile) isa=aarch64")
                return 0
            }
            return try vm_session(config).run()
        default:
            throw xew_error(usage, 2)
        }
        #endif
    }
}
