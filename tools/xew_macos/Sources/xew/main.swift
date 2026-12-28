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
        let args = Array(arguments.dropFirst())
        if arguments.isEmpty || command == "attach" {
            guard args.isEmpty else { throw xew_error(usage, 2) }
            if let status = try attached_terminal().run(managed_instance(), optional: arguments.isEmpty) {
                return status
            }
        }
        if command == "last-exit" && args.isEmpty { return try exit_history.show(managed_instance()) }
        if command == "start" && args.isEmpty { return try resident_client.start() }
        if command == "serve" && (args.isEmpty || args == ["--background"]) {
            guard ProcessInfo.processInfo.environment["XEW_GENERATION"] == nil else {
                throw xew_error("invalid_state serve requires a new generation")
            }
            let instance = try managed_instance()
            try instance.prepare(announce: false)
            let service = try resident_session(instance, background: !args.isEmpty)
            let status = try boot(instance.paths, instance: instance, resident: service)
            service.complete(status)
            return status
        }
        if command == "memory" {
            guard args.count <= 1, let mib = UInt32(args.first ?? "0"), args.isEmpty || mib >= 512 else {
                throw xew_error(usage, 2)
            }
            return try resident_client.call(managed_instance(), .memory, mib: mib) ?? 1
        }
        if let action = control_action(rawValue: command), action != .force && action != .perform {
            let force = action == .stop && args == ["--force"]
            guard args.isEmpty || force else { throw xew_error(usage, 2) }
            return try resident_client.call(managed_instance(), force ? .force : action) ?? 1
        }
        if let request = try agent_request.parse(command, args) {
            let instance = try managed_instance()
            if let result = try resident_client.call(instance, .perform, request: request) { return result }
            try instance.prepare(announce: trace_agent)
            return try boot(instance.paths, instance: instance, request: request)
        }
        let paths = args.map { URL(fileURLWithPath: $0) }
        if paths.isEmpty && (command == "run" || command == "validate") {
            let instance = try managed_instance()
            if command == "run" { try instance.prepare(announce: true) }
            return try boot(instance.paths, instance: instance, validate: command == "validate")
        }
        switch (command, paths.count) {
        case ("init", 2):
            try initialize_identity(variables: paths[0], identifier: paths[1])
            print("xew: instance identity initialized")
            return 0
        case ("run", 4), ("validate", 4):
            return try boot(paths, validate: command == "validate")
        default:
            throw xew_error(usage, 2)
        }
        #endif
    }

    @MainActor private static func boot(_ paths: [URL], instance: managed_instance? = nil, validate: Bool = false,
                                        request: agent_request? = nil, resident: resident_session? = nil) throws -> Int32 {
        let files = try instance_files(paths)
        defer { withExtendedLifetime(files) {} }
        let config = try files.configuration(agent: request != nil || resident != nil, console: resident?.console)
        try config.validate()
        if validate {
            print("xew: configuration valid profile=\(profile) isa=aarch64")
            return 0
        }
        let mode: session_mode = resident != nil ? .resident : request != nil ? .command : .interactive
        let history = try instance.map { exit_history($0, machine: try files.locked_identity(), mode: mode) }
        return try vm_session(config, request: request, resident: resident, history: history).run()
    }
}
