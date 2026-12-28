// SPDX-License-Identifier: LicenseRef-MITNC-1.0

import CryptoKit
import Darwin
import Foundation

// Source builds retain a sparse raw FAT32 image. A portable package carries
// only its first 2 MiB, followed by the SHA-256 of those bytes. The packager
// verifies that the entire omitted tail is zero.
enum work_template {
    private static let prefix_size = 2 * 1024 * 1024
    private static let disk_size: off_t = 512 * 1024 * 1024
    case raw(URL)
    case seed(Data)

    init(_ system: URL) throws {
        let image = system.appendingPathComponent("work_template.img")
        var info = stat()
        if lstat(image.path, &info) == 0 {
            guard info.st_mode & S_IFMT == S_IFREG, info.st_size == Self.disk_size else {
                throw xew_error("invalid_config expected a 512 MiB work template")
            }
            self = .raw(image)
            return
        }
        guard errno == ENOENT else { throw xew_error("disk_io cannot inspect work template") }
        let path = system.appendingPathComponent("work_template.seed")
        let fd = open(path.path, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)
        guard fd >= 0 else { throw xew_error("missing_image expected an XEW work template") }
        let handle = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
        let size = Self.prefix_size + SHA256.byteCount
        guard fstat(fd, &info) == 0, info.st_mode & S_IFMT == S_IFREG, info.st_size == size,
              let data = try handle.read(upToCount: size + 1), data.count == size else {
            throw xew_error("invalid_config malformed work seed")
        }
        let prefix = data.prefix(Self.prefix_size)
        guard data.suffix(SHA256.byteCount).elementsEqual(SHA256.hash(data: prefix)) else {
            throw xew_error("invalid_config work seed checksum mismatch")
        }
        self = .seed(prefix)
    }

    func create(_ disk: URL) throws {
        switch self {
        case .raw(let raw):
            let flags = copyfile_flags_t(COPYFILE_CLONE | COPYFILE_DATA_SPARSE | COPYFILE_EXCL | COPYFILE_NOFOLLOW)
            guard copyfile(raw.path, disk.path, nil, flags) == 0, chmod(disk.path, 0o600) == 0 else {
                throw xew_error("disk_io cannot provision work disk errno=\(errno)")
            }
        case .seed(let seed):
            let fd = open(disk.path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0o600)
            guard fd >= 0 else { throw xew_error("disk_io cannot create work disk errno=\(errno)") }
            let file = FileHandle(fileDescriptor: fd, closeOnDealloc: true)
            do {
                try file.write(contentsOf: seed)
                try file.truncate(atOffset: UInt64(Self.disk_size))
                try file.synchronize()
                try file.close()
            } catch { throw xew_error("disk_io cannot initialize work disk \(error_summary(error))") }
        }
    }
}
