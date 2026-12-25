package com.octopath0.mali;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.*;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import org.json.JSONObject;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.zip.*;
public class DriverActivity extends AppCompatActivity {
    private TextView statusView;
    private final ActivityResultLauncher<String[]> picker = registerForActivityResult(
        new ActivityResultContracts.OpenDocument(), this::importDriverZip);
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        FileLogger.init();
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(48, 48, 48, 48);
        statusView = new TextView(this);
        statusView.setText(getCurrentDriverInfo());
        Button btnPick = new Button(this);
        btnPick.setText("Import Custom Driver (.zip)");
        btnPick.setOnClickListener(v -> picker.launch(new String[]{"application/zip", "application/octet-stream", "*/*"}));
        Button btnReset = new Button(this);
        btnReset.setText("Gunakan Driver Sistem (Mali Default)");
        btnReset.setOnClickListener(v -> { clearDriverDir(); statusView.setText(getCurrentDriverInfo()); });
        root.addView(statusView); root.addView(btnPick); root.addView(btnReset);
        setContentView(root);
    }
    private File getDriverDir() {
        File d = new File(getFilesDir(), "gpu_driver");
        if (!d.exists()) d.mkdirs();
        return d;
    }
    private void clearDriverDir() {
        File[] files = getDriverDir().listFiles();
        if (files != null) for (File x : files) x.delete();
        FileLogger.writeLine("[driver] Reset ke driver sistem Mali.");
    }
    private String getCurrentDriverInfo() {
        File meta = new File(getDriverDir(), "meta.json");
        if (!meta.exists()) return "Driver Aktif: Sistem Default (Mali)";
        try (FileInputStream fis = new FileInputStream(meta)) {
            String raw = new String(fis.readAllBytes(), StandardCharsets.UTF_8).replace("\uFEFF", "");
            JSONObject obj = new JSONObject(raw);
            return "Driver Aktif: " + obj.optString("name", "Custom") + " (" + obj.optString("driverVersion", "?") + ")\nLibrary: " + obj.optString("libraryName", "-");
        } catch (Exception e) { return "Driver Aktif: Custom (meta.json tidak terbaca: " + e.getMessage() + ")"; }
    }
    private void importDriverZip(Uri uri) {
        if (uri == null) return;
        clearDriverDir();
        File outDir = getDriverDir();
        String foundMetaJson = null;
        String firstSoName = null;
        try (InputStream is = getContentResolver().openInputStream(uri); ZipInputStream zis = new ZipInputStream(is)) {
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                if (entry.isDirectory()) continue;
                String baseName = new File(entry.getName()).getName();
                if (baseName.isEmpty()) continue;
                File outFile = new File(outDir, baseName);
                try (FileOutputStream fos = new FileOutputStream(outFile)) {
                    byte[] buf = new byte[8192]; int len;
                    while ((len = zis.read(buf)) > 0) fos.write(buf, 0, len);
                }
                if (baseName.equalsIgnoreCase("meta.json")) {
                    foundMetaJson = new String(java.nio.file.Files.readAllBytes(outFile.toPath()), StandardCharsets.UTF_8).replace("\uFEFF", "");
                } else if (baseName.endsWith(".so") && firstSoName == null) {
                    firstSoName = baseName;
                }
            }
            if (foundMetaJson == null && firstSoName != null) {
                JSONObject autoMeta = new JSONObject();
                autoMeta.put("schemaVersion", 1);
                autoMeta.put("name", "PanVK / Custom Vulkan Driver");
                autoMeta.put("driverVersion", "custom");
                autoMeta.put("libraryName", firstSoName);
                foundMetaJson = autoMeta.toString(2);
                java.nio.file.Files.write(new File(outDir, "meta.json").toPath(), foundMetaJson.getBytes(StandardCharsets.UTF_8));
                FileLogger.writeLine("[driver] meta.json tidak ditemukan di zip, dibuat otomatis untuk: " + firstSoName);
            } else if (foundMetaJson != null) {
                JSONObject obj = new JSONObject(foundMetaJson);
                FileLogger.writeLine("[driver] meta.json terbaca: " + obj.optString("name") + " -> " + obj.optString("libraryName"));
            }
            statusView.setText(getCurrentDriverInfo());
        } catch (Exception e) {
            FileLogger.writeLine("[driver] Gagal import zip: " + e.getMessage());
            statusView.setText("Gagal import driver: " + e.getMessage());
        }
    }
    public static String getSelectedDriverLibraryPath(android.content.Context ctx) { File dir = new File(ctx.getFilesDir(), "gpu_driver"); File meta = new File(dir, "meta.json"); if (meta.exists()) { try (FileInputStream fis = new FileInputStream(meta)) { String raw = new String(fis.readAllBytes(), StandardCharsets.UTF_8).replace("\uFEFF", ""); String lib = new JSONObject(raw).optString("libraryName", ""); if (!lib.isEmpty()) { File so = new File(dir, lib); if (so.exists()) return so.getAbsolutePath(); } } catch (Exception ignored) {} } File[] fs = dir.listFiles((d1, name) -> name.endsWith(".so")); return (fs != null && fs.length > 0) ? fs[0].getAbsolutePath() : ""; }
}