package org.minecraftc;

import org.json.*;
import java.io.*;
import java.nio.file.*;
import java.util.*;

import static java.nio.charset.StandardCharsets.UTF_8;
import static java.nio.file.LinkOption.NOFOLLOW_LINKS;
import static java.nio.file.StandardCopyOption.ATOMIC_MOVE;
import static org.minecraftc.PluginArchive.require;

/** All staging, rollback and consent records live outside the scanned mods tree. */
final class PluginStore {
    final Path root, mods, pending, trust, work;
    final boolean enabled;
    private final Set<String> reserved = new HashSet<>();

    PluginStore(Path root, JSONArray builtins, boolean enabled) throws Exception {
        this.root = root;
        this.enabled = enabled;
        mods = root.resolve("mods");
        pending = root.resolve("plugin-pending");
        trust = root.resolve("plugin-trust");
        work = root.resolve("plugin-import");
        for (int i=0; i<builtins.length(); ++i) reserved.add(builtins.getString(i));
        reserved.add("minecraftc");
        for (Path dir : Arrays.asList(mods, pending, trust)) {
            Files.createDirectories(dir);
            require(Files.isDirectory(dir, NOFOLLOW_LINKS));
        }
    }

    static void clear(Path path) throws IOException {
        if (Files.isDirectory(path, NOFOLLOW_LINKS)) {
            try (DirectoryStream<Path> children = Files.newDirectoryStream(path)) {
                for (Path child : children) clear(child);
            }
        }
        Files.deleteIfExists(path);
    }

    static String read(Path path) throws IOException {
        require(Files.isRegularFile(path, NOFOLLOW_LINKS) && Files.size(path) <= (16 << 20));
        return new String(Files.readAllBytes(path), UTF_8);
    }

    private static void write(Path path, String text) throws IOException {
        Path tmp = Files.createTempFile(path.getParent(), "plugin-", ".tmp");
        try {
            Files.write(tmp, text.getBytes(UTF_8));
            Files.move(tmp, path, ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } finally { Files.deleteIfExists(tmp); }
    }

    private void checkId(String id) throws IOException {
        require(id.matches("[a-z0-9_.-]{1,128}") && !id.equals(".") && !id.equals("..") &&
                !reserved.contains(id));
    }

    final class Candidate {
        final Path dir;
        final JSONObject manifest;
        final String id, version, entry, hash, previous;

        Candidate(Path dir) throws Exception {
            this.dir = dir;
            manifest = new JSONObject(read(dir.resolve("mod.json")));
            id = manifest.getString("id");
            checkId(id);
            version = manifest.getString("version");
            require(version.length() <= 128 && version.matches("[0-9]+\\.[0-9]+\\.[0-9]+([-+][a-zA-Z0-9.+-]+)?"));
            require(manifest.getInt("api")==1 && (!manifest.has("package_format") ||
                    (manifest.getInt("package_format")==1 && !manifest.has("data"))));
            if (manifest.has("data"))
                require(Files.isRegularFile(PluginArchive.child(dir,manifest.getString("data")),NOFOLLOW_LINKS));
            entry = manifest.has("native") ? manifest.getJSONObject("native").getString("android") : "";
            if (manifest.has("native")) {
                require(enabled);
                PluginArchive.checkLibrary(dir, entry);
                require(dir.resolve(entry).toFile().setReadOnly());
            }
            hash = PluginArchive.digest(dir);
            Path installed = mods.resolve(id);
            require(!Files.exists(pending.resolve(id), NOFOLLOW_LINKS));
            if (Files.exists(installed, NOFOLLOW_LINKS)) {
                require(Files.isDirectory(installed, NOFOLLOW_LINKS));
                previous = new JSONObject(read(installed.resolve("mod.json"))).getString("version");
            } else previous = "";
        }

        void approve() throws Exception {
            Path txn = Files.createDirectory(work.resolve("transaction"));
            Files.move(dir, txn.resolve("payload"), ATOMIC_MOVE);
            write(txn.resolve("approval"), hash);
            Files.move(txn, pending.resolve(id), ATOMIC_MOVE);
        }
    }

    void publish() throws Exception {
        clear(work);
        try (DirectoryStream<Path> transactions = Files.newDirectoryStream(pending)) {
            for (Path txn : transactions) {
                try { publishOne(txn); }
                catch (Exception failure) {
                    java.util.logging.Logger.getLogger("MinecraftC").log(java.util.logging.Level.WARNING,
                            "Plugin update failed: "+txn.getFileName(),failure);
                }
            }
        }
    }

    private void publishOne(Path txn) throws Exception {
        String id = txn.getFileName().toString();
        checkId(id);
        require(Files.isDirectory(txn, NOFOLLOW_LINKS));
        Path active = mods.resolve(id), payload = txn.resolve("payload"), old = txn.resolve("old");
        Path trash = root.resolve("plugin-retired");
        clear(trash);
        // Presence of payload distinguishes pre-swap from post-swap after process death.
        boolean staged = Files.exists(payload, NOFOLLOW_LINKS);
        Path source = staged ? payload : active;
        String hash;
        try {
            hash = read(txn.resolve("approval"));
            require(hash.equals(PluginArchive.digest(source)));
        } catch (Exception failure) {
            if (!staged && Files.exists(active, NOFOLLOW_LINKS)) Files.move(active, payload, ATOMIC_MOVE);
            if (Files.exists(old, NOFOLLOW_LINKS)) Files.move(old, active, ATOMIC_MOVE);
            Files.move(txn, trash, ATOMIC_MOVE);
            clear(trash);
            throw new IOException("Staged plugin changed",failure);
        }
        JSONObject info = new JSONObject(read(source.resolve("mod.json")));
        require(id.equals(info.getString("id")));
        if (info.has("native") && !enabled) return;
        if (staged) {
            if (Files.exists(active, NOFOLLOW_LINKS)) Files.move(active, old, ATOMIC_MOVE);
            try { Files.move(payload, active, ATOMIC_MOVE); }
            catch (IOException failure) {
                if (Files.exists(old, NOFOLLOW_LINKS)) Files.move(old, active, ATOMIC_MOVE);
                throw failure;
            }
        }
        if (info.has("native")) write(trust.resolve(id), hash);
        else Files.deleteIfExists(trust.resolve(id));
        Path settings = root.resolve("plugins.json");
        JSONObject switches = Files.exists(settings) ? new JSONObject(read(settings)) : new JSONObject();
        write(settings, switches.put(id,true).toString());
        Files.move(txn, trash, ATOMIC_MOVE);
        clear(trash);
    }

    boolean authorized(String id, String entry) throws Exception {
        checkId(id);
        Path dir = mods.resolve(id);
        require(enabled && Files.isDirectory(dir, NOFOLLOW_LINKS));
        String approved = read(trust.resolve(id));
        require(approved.equals(PluginArchive.digest(dir)));
        JSONObject info = new JSONObject(read(dir.resolve("mod.json")));
        require(id.equals(info.getString("id")) && entry.equals(info.getJSONObject("native").getString("android")));
        PluginArchive.checkLibrary(dir, entry);
        return dir.resolve(entry).toFile().setReadOnly();
    }
}
