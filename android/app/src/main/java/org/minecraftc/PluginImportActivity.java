package org.minecraftc;

import android.app.*;
import android.content.*;
import android.net.Uri;
import android.os.Bundle;
import android.widget.*;
import java.io.InputStream;
import java.lang.ref.WeakReference;
import java.nio.file.*;
import java.util.concurrent.*;
import org.json.*;

/** Non-exported picker host. No URI permissions are retained after import. */
public final class PluginImportActivity extends Activity {
    private static final ExecutorService worker = Executors.newSingleThreadExecutor();
    private static WeakReference<Activity> game = new WeakReference<>(null);
    private static PluginStore store;
    private static boolean enabled;
    private String[] labels;
    private static native boolean validateManifest(byte[] bytes);

    // Called by the native Android adapter on the SDL thread.
    public static boolean initialize(Activity activity, boolean allowNative) {
        game = new WeakReference<>(activity);
        enabled = allowNative;
        return true;
    }

    public static boolean prepare(String path, String reserved) throws Exception {
        Activity activity = game.get();
        Path root = Paths.get(path).toRealPath();
        if (activity == null || !root.equals(activity.getFilesDir().toPath().toRealPath())) return false;
        store = new PluginStore(root, new JSONArray(reserved), enabled);
        store.publish();
        return true;
    }

    public static boolean authorized(String id, String entry) {
        try { return store != null && store.authorized(id,entry); }
        catch (Exception e) { android.util.Log.w("MinecraftC","Untrusted plugin: "+id,e); return false; }
    }

    public static boolean open(String labels, String unused) {
        Activity activity = game.get();
        if (store == null || activity == null || activity.isFinishing()) return false;
        activity.startActivity(new Intent(activity,PluginImportActivity.class).putExtra("labels",labels));
        return true;
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        if (store == null || state != null) { finish(); return; }
        labels = getIntent().getStringExtra("labels").split("\\|",-1);
        setContentView(new ProgressBar(this));
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra(Intent.EXTRA_MIME_TYPES,new String[]{"application/zip","application/x-zip-compressed",
                        "application/octet-stream"}),1);
        } catch (ActivityNotFoundException e) { failed(e); }
    }

    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if (request!=1 || result!=RESULT_OK || data==null || data.getData()==null) { finish(); return; }
        Uri uri = data.getData();
        worker.execute(() -> {
            try {
                Path work = store.work;
                PluginStore.clear(work);
                Files.createDirectory(work);
                Path zip = work.resolve("input.zip");
                try (InputStream in = getContentResolver().openInputStream(uri)) {
                    PluginArchive.copy(in,zip,PluginArchive.INPUT,null);
                }
                Path dir = PluginArchive.extract(zip,work.resolve("files"));
                Files.delete(zip);
                // Reject duplicate keys, deep JSON and incompatible updates before consent.
                Path manifest = dir.resolve("mod.json");
                PluginArchive.require(Files.size(manifest) <= (16 << 20) &&
                        validateManifest(Files.readAllBytes(manifest)));
                PluginStore.Candidate candidate = store.new Candidate(dir);
                String details = describe(candidate);
                runOnUiThread(() -> confirm(candidate,details));
            } catch (Exception e) { failed(e); }
        });
    }

    private String describe(PluginStore.Candidate candidate) throws JSONException {
        JSONObject manifest = candidate.manifest;
        JSONObject localized = manifest.optJSONObject("description");
        String text = localized==null ? manifest.optString("description","")
                : localized.optString(labels[0],localized.optString("en_us",""));
        StringBuilder message = new StringBuilder();
        if (!candidate.entry.isEmpty()) message.append(labels[2]).append("\n\n");
        message.append(candidate.entry.isEmpty()?labels[6]:labels[7]).append("\n")
               .append(candidate.id).append("   ");
        if (!candidate.previous.isEmpty()) message.append(candidate.previous).append(" \u2192 ");
        message.append(candidate.version).append("\n").append(labels[8]).append("  ");
        JSONArray deps = manifest.optJSONArray("dependencies");
        if (deps==null || deps.length()==0) message.append("\u2014");
        else for (int i=0;i<deps.length();++i) {
            JSONObject dep = deps.getJSONObject(i);
            if (i>0) message.append(", ");
            message.append(dep.getString("id"));
            if (dep.optBoolean("optional")) message.append(" (?)");
        }
        message.append("\n\n").append(manifest.optString("name",candidate.id)).append("\n").append(text);
        return message.toString();
    }

    private void confirm(PluginStore.Candidate candidate, String message) {
        if (isFinishing() || isDestroyed()) return;
        new AlertDialog.Builder(this).setTitle(labels[1]).setMessage(message)
            .setNegativeButton(labels[5],(dialog,which)->finish())
            .setOnCancelListener(dialog->finish())
            .setPositiveButton(labels[1],(dialog,which)->worker.execute(()->{
                try {
                    candidate.approve();
                    runOnUiThread(()->{
                        Toast.makeText(this,labels[3],Toast.LENGTH_LONG).show();
                        finish();
                    });
                } catch(Exception e) { failed(e); }
            })).show();
    }

    private void failed(Exception e) {
        android.util.Log.w("MinecraftC","Plugin import failed",e);
        runOnUiThread(()->{
            if (isFinishing() || isDestroyed()) return;
            new AlertDialog.Builder(this).setMessage(labels[4]).setPositiveButton(labels[5],(d,w)->finish())
                    .setOnCancelListener(d->finish()).show();
        });
    }

    @Override protected void onDestroy() {
        if (store != null) worker.execute(()->{
            try { PluginStore.clear(store.work); }
            catch (Exception e) { android.util.Log.w("MinecraftC","Plugin staging cleanup failed",e); }
        });
        super.onDestroy();
    }
}
