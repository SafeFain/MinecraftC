package org.minecraftc;

import java.nio.file.*;
import org.json.*;

// Run with Android's org.json implementation and the native_demo ZIP.
public final class PluginStoreTest {
    private static final String ID = "native_demo";
    private static final String ENTRY = "android/arm64-v8a/libnative_demo.so";
    private static void check(boolean ok) {
        if (!ok) throw new AssertionError("Unexpected plugin store state");
    }
    private static PluginStore.Candidate candidate(PluginStore store, Path zip) throws Exception {
        Files.createDirectories(store.work);
        return store.new Candidate(PluginArchive.extract(zip,store.work.resolve("files")));
    }
    private static void reject(PluginArchiveTest.Check action) throws Exception {
        try { action.run(); }
        catch (java.io.IOException expected) { return; }
        throw new AssertionError("Expected plugin rejection");
    }

    // Windows denies unlinking read-only files even with a writable parent.
    private static void allowCleanup(Path file) {
        if (java.io.File.separatorChar == (char)92) file.toFile().setWritable(true);
    }

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("plugin-store");
        Path zip = Paths.get(args[0]);
        try {
            PluginStore store = new PluginStore(root,new JSONArray(),true);
            Path active = store.mods.resolve(ID), txn = store.pending.resolve(ID);
            Path settings = root.resolve("plugins.json");
            PluginStore.Candidate first = candidate(store,zip);
            check(first.previous.isEmpty() && !Files.exists(active));
            allowCleanup(first.dir.resolve(ENTRY));
            store.publish(); // canceled
            check(!Files.exists(active));
            candidate(store,zip).approve();
            check(!Files.exists(active));
            store.publish();
            check(store.authorized(ID,ENTRY));
            reject(()->store.authorized(ID,"different.so"));
            check(new JSONObject(PluginStore.read(settings)).getBoolean(ID));
            Path extra = Files.write(active.resolve("extra"),new byte[]{1});
            reject(()->store.authorized(ID,ENTRY));
            Files.delete(extra);

            for (int step=0;step<=2;step++) {
                PluginStore.Candidate update = candidate(store,zip);
                check(update.previous.equals("1.0.0"));
                update.approve();
                allowCleanup(active.resolve(ENTRY));
                if (step>0) Files.move(active,txn.resolve("old"));
                if (step>1) Files.move(txn.resolve("payload"),active);
                store.publish();
                check(!Files.exists(txn) && store.authorized(ID,ENTRY));
            }
            // Reject changed bytes even if the old package has already been moved.
            candidate(store,zip).approve();
            allowCleanup(txn.resolve("payload").resolve(ENTRY));
            Files.write(txn.resolve("payload/extra"),new byte[]{1});
            Files.move(active,txn.resolve("old"));
            store.publish();
            check(!Files.exists(txn) && store.authorized(ID,ENTRY));

            PluginStore off = new PluginStore(root,new JSONArray(),false);
            reject(()->off.authorized(ID,ENTRY));
            reject(()->candidate(off,zip));
            off.publish();
            PluginStore reserved = new PluginStore(root,new JSONArray().put(ID),true);
            reject(()->candidate(reserved,zip));
            reserved.publish();

            Path data = Files.createDirectories(store.work.resolve("data"));
            Files.write(data.resolve("mod.json"),
                "{\"id\":\"data_demo\",\"version\":\"1.0.0\",\"api\":1,\"package_format\":1}".getBytes("UTF-8"));
            off.new Candidate(data).approve();
            off.publish();
            check(Files.exists(off.mods.resolve("data_demo/mod.json")));
        } finally {
            // Imported modules are deliberately made read-only, including on Windows.
            try (java.util.stream.Stream<Path> paths = Files.walk(root)) {
                paths.filter(Files::isRegularFile).forEach(p->p.toFile().setWritable(true));
            }
            PluginStore.clear(root);
        }
    }
}
