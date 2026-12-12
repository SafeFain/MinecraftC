package org.minecraftc;

import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

public final class PluginArchiveTest {
    interface Check { void run() throws Exception; }
    private static void reject(Check action) throws Exception {
        try { action.run(); }
        catch (IOException expected) { return; }
        throw new AssertionError("Invalid input was accepted");
    }

    private static byte[] zip(String... names) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (String name : names) {
                zip.putNextEntry(new ZipEntry(name));
                zip.write(1);
                zip.closeEntry();
            }
        }
        return out.toByteArray();
    }

    private static Path extract(Path parent,byte[] archive) throws IOException {
        Path temp = Files.createTempDirectory(parent,"case");
        return PluginArchive.extract(Files.write(temp.resolve("in.zip"),archive),temp.resolve("out"));
    }

    public static void main(String[] args) throws Exception {
        Path temp = Files.createTempDirectory("plugin-archive");
        try {
            for (int i=0;i<args.length;i+=2) {
                Path packageRoot = PluginArchive.extract(Paths.get(args[i]),temp.resolve("package"+i));
                String entry = args[i+1];
                PluginArchive.checkLibrary(packageRoot,entry);
                Path so = packageRoot.resolve(args[i+1]);
                String hash = PluginArchive.digest(packageRoot);
                byte[] data = Files.readAllBytes(so);
                data[18]=62;
                Files.write(so,data);
                reject(()->PluginArchive.checkLibrary(packageRoot,entry));
                if (hash.equals(PluginArchive.digest(packageRoot))) throw new AssertionError("Tampering missed");
            }
            Path wrapped = extract(temp,zip("sample/mod.json","sample/lang/en_us.json"));
            if (!wrapped.endsWith("sample")) throw new AssertionError("Unexpected root");
            for (String path : new String[]{"../bad","/bad","a/../bad","a\\bad","C:/bad","a//b","./bad"})
                reject(()->extract(temp,zip("mod.json",path)));
            reject(()->extract(temp,zip("a/mod.json","b/mod.json")));
            reject(()->extract(temp,zip("mod.json","a","a/file")));
            reject(()->PluginArchive.copy(new ByteArrayInputStream(new byte[11]),temp.resolve("limit"),10,null));
            byte[] link = zip("mod.json");
            for (int i=0;i<link.length-46;i++)
                if (link[i]==80 && link[i+1]==75 && link[i+2]==1 && link[i+3]==2)
                    link[i+41]=(byte)0xa0;
            reject(()->extract(temp,link));
            byte[] duplicate = zip("mod.json","bad.json");
            for (int i=0;i<duplicate.length-8;i++)
                if (duplicate[i]=='b' && duplicate[i+1]=='a' && duplicate[i+2]=='d') {
                    duplicate[i]='m'; duplicate[i+1]='o'; duplicate[i+2]='d';
                }
            reject(()->extract(temp,duplicate));
            String[] names = new String[PluginArchive.ENTRIES+1];
            Arrays.setAll(names, i->"file"+i);
            reject(()->extract(temp,zip(names)));
        } finally {
            try (java.util.stream.Stream<Path> files = Files.walk(temp)) {
                for (Path file : (Iterable<Path>)files.sorted(Comparator.reverseOrder())::iterator)
                    Files.delete(file);
            }
        }
    }
}
