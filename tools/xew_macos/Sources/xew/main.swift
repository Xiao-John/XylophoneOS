// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation
import Virtualization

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
        #if !arch(arm64)
        throw xew_error("unsupported_profile Apple Silicon required")
        #else
        let request = try agent_request.parse(command, Array(arguments.dropFirst()))
        var paths = request == nil ? arguments.dropFirst().map { URL(fileURLWithPath: $0) } : []
        if request != nil || (paths.isEmpty && (command == "run" || command == "validate")) {
            let instance = try managed_instance()
            if command != "validate" { try instance.prepare(announce: request == nil || trace_agent) }
            paths = instance.paths
        }
        switch (request == nil ? command : "run", paths.count) {
        case ("init", 2):
            try initialize_identity(variables: paths[0], identifier: paths[1])
            print("xew: instance identity initialized")
            return 0
        case ("run", 4), ("validate", 4):
            let files = try instance_files(paths)
            defer { withExtendedLifetime(files) {} }
            let config = try files.configuration(agent: request != nil)
            try config.validate()
            if command == "validate" {
                print("xew: configuration valid profile=\(profile) isa=aarch64")
                return 0
            }
            return try vm_session(config, request: request).run()
        default:
            throw xew_error(usage, 2)
        }
        #endif
    }
}
