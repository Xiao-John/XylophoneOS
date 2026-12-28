// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import CryptoKit
import Darwin
import Foundation
import Virtualization

let profile = "apple_vz_aarch64_v1"
let trace_agent = ProcessInfo.processInfo.environment["XEW_TRACE"] == "1"

struct file_identity: Hashable, Codable {
    let device: dev_t
    let inode: ino_t
    init(_ info: stat) {
        device = info.st_dev
        inode = info.st_ino
    }
}

func initialize_identity(variables: URL, identifier: URL) throws {
    guard variables.standardizedFileURL != identifier.standardizedFileURL else {
        throw xew_error("invalid_config duplicate identity files")
    }
    for url in [variables, identifier] {
        var info = stat()
        guard lstat(url.path, &info) != 0 && errno == ENOENT else {
            throw xew_error("invalid_config path already exists or cannot be inspected: \(url.lastPathComponent)")
        }
    }
    // O_EXCL also refuses dangling links and racing creators. If the store
    // creation fails, roll back only the still-owned identifier.
    let fd = open(identifier.path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0o600)
    guard fd >= 0 else { throw xew_error("disk_io cannot create machine identifier errno=\(errno)") }
    let output = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
    do {
        try output.write(contentsOf: VZGenericMachineIdentifier().dataRepresentation)
        try output.synchronize()
        _ = try VZEFIVariableStore(creatingVariableStoreAt: variables, options: [])
        guard chmod(variables.path, 0o600) == 0 else { throw xew_error("disk_io EFI permissions") }
    } catch {
        var created = stat(), current = stat()
        if fstat(fd, &created) == 0 && lstat(identifier.path, &current) == 0 &&
            file_identity(created) == file_identity(current) {
            _ = unlink(identifier.path)
        }
        throw xew_error("disk_io identity creation failed \(error_summary(error))")
    }
    withExtendedLifetime(output) {}
}

// Keep the identities and advisory locks alive through the final VM callback.
// Distinct strings can refer to the same inode, including through hard links.
final class instance_files {
    private let paths: [URL]
    private var handles: [FileHandle] = []

    init(_ paths: [URL]) throws {
        self.paths = paths
        var identities = Set<file_identity>()
        for (index, url) in paths.enumerated() {
            var before = stat(), opened = stat()
            guard lstat(url.path, &before) == 0 else {
                throw xew_error("missing_image \(url.lastPathComponent)")
            }
            guard before.st_mode & S_IFMT == S_IFREG else {
                throw xew_error("image_not_regular \(url.lastPathComponent)")
            }
            guard identities.insert(file_identity(before)).inserted else {
                throw xew_error("invalid_config duplicate instance files")
            }
            let access = (index == 1 || index == 3) ? O_RDWR : O_RDONLY
            let fd = open(url.path, access | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)
            guard fd >= 0 else { throw xew_error("disk_io open failed errno=\(errno)") }
            handles.append(FileHandle(fileDescriptor: fd, closeOnDealloc: true))
            guard fstat(fd, &opened) == 0 && file_identity(before) == file_identity(opened) else {
                throw xew_error("invalid_config instance path changed")
            }
            // VZ takes its own whole-file locks on the EFI store and disks.
            // A separate lock on the opaque machine identity serializes XEW.
            guard index != 2 || flock(fd, LOCK_EX | LOCK_NB) == 0 else {
                throw xew_error("busy instance file in use: \(url.lastPathComponent)")
            }
            guard opened.st_size > 0 && (index != 2 || opened.st_size <= 4096) else {
                throw xew_error("invalid_config invalid file size: \(url.lastPathComponent)")
            }
        }
    }

    func locked_identity() throws -> file_identity {
        var info = stat()
        guard fstat(handles[2].fileDescriptor, &info) == 0 else { throw xew_error("disk_io machine identity") }
        return file_identity(info)
    }

    @MainActor func configuration(agent: Bool, console: resident_console?) throws -> VZVirtualMachineConfiguration {
        let configuration = VZVirtualMachineConfiguration()
        let platform = VZGenericPlatformConfiguration()
        guard let data = try handles[2].read(upToCount: 4097), data.count <= 4096,
              let machine_id = VZGenericMachineIdentifier(dataRepresentation: data) else {
            throw xew_error("invalid_config invalid machine identifier")
        }
        platform.machineIdentifier = machine_id
        configuration.platform = platform
        let loader = VZEFIBootLoader()
        loader.variableStore = VZEFIVariableStore(url: paths[1])
        configuration.bootLoader = loader
        let environment = ProcessInfo.processInfo.environment
        let cpuLimit = min(16, VZVirtualMachineConfiguration.maximumAllowedCPUCount)
        let available = min(cpuLimit, ProcessInfo.processInfo.activeProcessorCount)
        // Leave room for the platform RAM base and PCI windows inside the 36-bit IPA.
        let hostMiB = Int(ProcessInfo.processInfo.physicalMemory >> 20)
        let memoryLimit = min(48 * 1024, hostMiB, Int(VZVirtualMachineConfiguration.maximumAllowedMemorySize >> 20)) / 64 * 64
        let automaticMiB = min(memoryLimit, max(512, hostMiB / 4 / 64 * 64))
        guard let cpus = Int(environment["XEW_CPUS"] ?? String(available)),
              cpus >= 1 && cpus <= cpuLimit,
              let mib = Int(environment["XEW_MEMORY_MIB"] ?? String(automaticMiB)),
              mib >= 512 && mib <= memoryLimit && mib % 64 == 0 else {
            throw xew_error("invalid_config XEW_CPUS=1...\(cpuLimit) XEW_MEMORY_MIB=512...\(memoryLimit) step=64")
        }
        configuration.cpuCount = cpus
        configuration.memorySize = UInt64(mib) << 20
        configuration.storageDevices = try [0, 3].map { index in
            let disk = try VZDiskImageStorageDeviceAttachment(url: paths[index], readOnly: index == 0)
            return VZVirtioBlockDeviceConfiguration(attachment: disk)
        }

        // Match the guest's two-queue, single-port Virtio console. Apple's
        // multiport configuration expects a separate control handshake.
        let port = VZVirtioConsoleDeviceSerialPortConfiguration()
        if agent {
            configuration.socketDevices = [VZVirtioSocketDeviceConfiguration()]
            if let console {
                let marker = paths[0].deletingLastPathComponent().appendingPathComponent("balloon_v1")
                var info = stat()
                if lstat(marker.path, &info) == 0, (info.st_mode & S_IFMT) == S_IFREG,
                   info.st_size == 32, let expected = try? Data(contentsOf: marker),
                   let esp = try? Data(contentsOf: paths[0], options: .mappedIfSafe),
                   expected.elementsEqual(SHA256.hash(data: esp)) {
                    configuration.memoryBalloonDevices = [VZVirtioTraditionalMemoryBalloonDeviceConfiguration()]
                }
                port.attachment = console.attachment
            } else {
                let log = trace_agent ? FileHandle.standardError : FileHandle(forWritingAtPath: "/dev/null")
                guard let log else { throw xew_error("host_resource command console") }
                port.attachment = VZFileHandleSerialPortAttachment(fileHandleForReading: nil, fileHandleForWriting: log)
            }
        } else {
            port.attachment = VZFileHandleSerialPortAttachment(
                fileHandleForReading: .standardInput, fileHandleForWriting: .standardOutput)
        }
        configuration.serialPorts = [port]
        return configuration
    }
}
