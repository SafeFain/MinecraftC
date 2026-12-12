package org.minecraftc;

import java.io.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.*;
import java.security.MessageDigest;
import java.util.*;
import java.util.zip.*;

import static java.nio.charset.StandardCharsets.UTF_8;
import static java.nio.file.LinkOption.NOFOLLOW_LINKS;

/** Bounded ZIP reader for an empty private staging directory. */
final class PluginArchive {
    static final long INPUT = 256L << 20, OUTPUT = 512L << 20;
    static final int ENTRIES = 4096;

    static void require(boolean condition) throws IOException {
        if (!condition) throw new IOException("Invalid plugin archive");
    }

    static Path child(Path root, String name) throws IOException {
        require(!name.isEmpty() && name.length() <= 1024 && !name.contains("\\") && !name.contains(":"));
        String[] parts = name.split("/", -1);
        require(parts.length <= 64);
        for (String part : parts)
            require(!part.isEmpty() && !part.equals(".") && !part.equals("..") && part.indexOf(0) < 0);
        Path path = root.resolve(name);
        require(path.startsWith(root));
        return path;
    }

    static long copy(InputStream in, Path out, long limit, CRC32 crc) throws IOException {
        long total = 0;
        byte[] buffer = new byte[32768];
        try (OutputStream stream = Files.newOutputStream(out, StandardOpenOption.CREATE_NEW)) {
            for (int n; (n = in.read(buffer)) != -1;) {
                total += n;
                require(total <= limit);
                stream.write(buffer, 0, n);
                if (crc != null) crc.update(buffer, 0, n);
            }
        }
        return total;
    }

    // ZipEntry on Android does not expose Unix file types. Inspect central
    // attributes before opening ZipFile, rejecting links, split ZIPs and ZIP64.
    private static int checkDirectory(Path archive) throws IOException {
        try (RandomAccessFile f = new RandomAccessFile(archive.toFile(), "r")) {
            long length = f.length();
            require(length >= 22 && length <= INPUT);
            byte[] tail = new byte[(int)Math.min(length, 65557)];
            f.seek(length - tail.length);
            f.readFully(tail);
            ByteBuffer b = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN);
            int p = tail.length - 22;
            while (p >= 0 && (b.getInt(p) != 0x06054b50 ||
                    p + 22 + (b.getShort(p+20) & 65535) != tail.length)) --p;
            require(p >= 0 && b.getInt(p+4) == 0);
            int count = b.getShort(p+10) & 65535;
            require(count > 0 && count <= ENTRIES && b.getShort(p+8) == count);
            long end = length - tail.length + p;
            int offset = b.getInt(p+16);
            require(offset >= 0 && end - offset == b.getInt(p+12) && end - offset <= (16 << 20));
            f.seek(offset);
            byte[] header = new byte[46];
            ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
            for (int i=0; i<count; ++i) {
                f.readFully(header);
                require(h.getInt(0) == 0x02014b50 && (h.getShort(8) & 1) == 0);
                int type = (h.getInt(38) >>> 16) & 0170000;
                require(type == 0 || type == 0100000 || type == 0040000);
                f.seek(f.getFilePointer() + (h.getShort(28)&65535) +
                       (h.getShort(30)&65535) + (h.getShort(32)&65535));
            }
            require(f.getFilePointer() == end);
            return count;
        }
    }

    static Path extract(Path zip, Path root) throws IOException {
        int count = checkDirectory(zip);
        Files.createDirectory(root);
        Set<Path> seen = new HashSet<>();
        long remaining = OUTPUT;
        try (ZipFile file = new ZipFile(zip.toFile())) {
            require(file.size() == count);
            Enumeration<? extends ZipEntry> entries = file.entries();
            while (entries.hasMoreElements()) {
                ZipEntry e = entries.nextElement();
                String name = e.getName();
                Path path = child(root, e.isDirectory() ? name.substring(0,name.length()-1) : name);
                require(seen.add(path));
                if (e.isDirectory()) {
                    require(e.getSize() == 0);
                    Files.createDirectories(path);
                    continue;
                }
                require(e.getSize() >= 0 && e.getSize() <= remaining);
                Files.createDirectories(path.getParent());
                CRC32 crc = new CRC32();
                try (InputStream stream = file.getInputStream(e)) {
                    long bytes = copy(stream, path, remaining, crc);
                    require(bytes == e.getSize() && crc.getValue() == e.getCrc());
                    remaining -= bytes;
                }
            }
        }
        if (!Files.isRegularFile(root.resolve("mod.json"), NOFOLLOW_LINKS)) {
            try (DirectoryStream<Path> children = Files.newDirectoryStream(root)) {
                Iterator<Path> it = children.iterator();
                require(it.hasNext());
                root = it.next();
                require(!it.hasNext() && Files.isDirectory(root, NOFOLLOW_LINKS));
            }
        }
        require(Files.isRegularFile(root.resolve("mod.json"), NOFOLLOW_LINKS));
        return root;
    }

    static void checkLibrary(Path root, String entry) throws IOException {
        Path so = child(root, entry);
        require(entry.endsWith(".so") && Files.isRegularFile(so, NOFOLLOW_LINKS));
        byte[] h = new byte[64];
        try (DataInputStream in = new DataInputStream(Files.newInputStream(so))) { in.readFully(h); }
        ByteBuffer elf = ByteBuffer.wrap(h).order(ByteOrder.LITTLE_ENDIAN);
        require(elf.getInt() == 0x464c457f && h[4]==2 && h[5]==1 && h[6]==1 &&
                elf.getShort(16)==3 && elf.getShort(18)==183);
    }

    static String digest(Path root) throws Exception {
        require(Files.isDirectory(root, NOFOLLOW_LINKS));
        MessageDigest hash = MessageDigest.getInstance("SHA-256");
        List<Path> files = new ArrayList<>();
        try (java.util.stream.Stream<Path> paths = Files.walk(root)) {
            Iterator<Path> it = paths.iterator();
            while (it.hasNext()) {
                Path file = it.next();
                if (Files.isDirectory(file, NOFOLLOW_LINKS)) continue;
                require(Files.isRegularFile(file, NOFOLLOW_LINKS) && files.size() < ENTRIES);
                files.add(file);
            }
        }
        Collections.sort(files);
        byte[] buffer = new byte[32768];
        for (Path file : files) {
            byte[] name = root.relativize(file).toString().replace(File.separatorChar,'/').getBytes(UTF_8);
            hash.update(ByteBuffer.allocate(12).putInt(name.length).putLong(Files.size(file)).array());
            hash.update(name);
            try (InputStream in = Files.newInputStream(file)) {
                for (int n; (n=in.read(buffer))!=-1;) hash.update(buffer,0,n);
            }
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : hash.digest()) hex.append(String.format(Locale.ROOT,"%02x", b & 255));
        return hex.toString();
    }
}
