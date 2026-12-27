// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import Darwin
import Foundation

// Only publish a complete first-run instance. An existing (even incomplete)
// directory always belongs to its owner. Never refresh a disk on rebuild.
struct managed_instance {
    let system: URL
    let directory: URL

    init() throws {
        let environment = ProcessInfo.processInfo.environment
        func location(_ name: String, _ fallback: URL) throws -> URL {
            guard let path = environment[name] else { return fallback }
            guard !path.isEmpty else { throw xew_error("invalid_config empty \(name)") }
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        guard let binary = Bundle.main.executableURL,
              let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
        else { throw xew_error("host_resource cannot resolve instance location") }
        system = try location("XEW_SYSTEM", binary.deletingLastPathComponent().appendingPathComponent("xew_guest"))
        directory = try location("XEW_INSTANCE", support.appendingPathComponent("XEW/default"))
    }

    var paths: [URL] {
        [system.appendingPathComponent("xos-uefi-esp.img"), directory.appendingPathComponent("efi.store"),
         directory.appendingPathComponent("machine.id"), directory.appendingPathComponent("work.img")]
    }

    func exists() throws -> Bool {
        var info = stat()
        if lstat(directory.path, &info) == 0 {
            guard info.st_mode & S_IFMT == S_IFDIR else { throw xew_error("invalid_config instance directory") }
            return true
        }
        guard errno == ENOENT else { throw xew_error("disk_io cannot inspect instance directory") }
        return false
    }

    func prepare(announce: Bool) throws {
        if try exists() { return }
        var info = stat()
        let template = system.appendingPathComponent("work_template.img")
        guard lstat(paths[0].path, &info) == 0, info.st_mode & S_IFMT == S_IFREG, info.st_size > 0,
              lstat(template.path, &info) == 0, info.st_mode & S_IFMT == S_IFREG,
              info.st_size == 512 * 1024 * 1024 else {
            throw xew_error("missing_image build the XEW guest and disk template with make xew")
        }
        let parent = directory.deletingLastPathComponent()
        let manager = FileManager.default
        try manager.createDirectory(at: parent, withIntermediateDirectories: true,
                                    attributes: [.posixPermissions: 0o700])
        let stage = parent.appendingPathComponent(".xew-\(UUID().uuidString)")
        guard mkdir(stage.path, 0o700) == 0 else { throw xew_error("disk_io cannot stage instance") }
        var published = false
        defer { if !published { try? manager.removeItem(at: stage) } }
        try initialize_identity(variables: stage.appendingPathComponent("efi.store"),
                                identifier: stage.appendingPathComponent("machine.id"))
        let disk = stage.appendingPathComponent("work.img")
        let flags = copyfile_flags_t(COPYFILE_CLONE | COPYFILE_DATA_SPARSE | COPYFILE_EXCL | COPYFILE_NOFOLLOW)
        guard copyfile(template.path, disk.path, nil, flags) == 0, chmod(disk.path, 0o600) == 0 else {
            throw xew_error("disk_io cannot provision work disk errno=\(errno)")
        }
        guard renamex_np(stage.path, directory.path, UInt32(RENAME_EXCL)) == 0 else {
            throw xew_error(errno == EEXIST ? "busy instance creation" : "disk_io cannot publish instance")
        }
        published = true
        if announce { diagnostic("initialized instance=\(directory.lastPathComponent) work_mib=512") }
    }
}
