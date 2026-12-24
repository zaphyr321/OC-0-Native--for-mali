package com.octopath0.mali;

import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.appcompat.app.AppCompatActivity;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Pengelola custom Vulkan driver (.zip) yang berisi {@code meta.json} dan library {@code .so}.
 */
public class DriverActivity extends AppCompatActivity {

    private static final String TAG = "Octopath0Driver";
    private static final String PREFS_NAME = "octopath0_driver_prefs";
    private static final String KEY_DRIVER_SO_PATH = "selected_driver_so";
    private static final String KEY_DRIVER_NAME = "selected_driver_name";

    private TextView driverInfoText;

    private final ActivityResultLauncher<String[]> zipPicker =
            registerForActivityResult(new ActivityResultContracts.OpenDocument(), this::onZipPicked);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (24 * getResources().getDisplayMetrics().density);
        layout.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText(R.string.driver_title);
        title.setTextSize(20f);
        layout.addView(title);

        driverInfoText = new TextView(this);
        driverInfoText.setPadding(0, pad / 2, 0, pad / 2);
        layout.addView(driverInfoText);

        Button importBtn = new Button(this);
        importBtn.setText(R.string.driver_import_zip);
        importBtn.setOnClickListener(v -> zipPicker.launch(new String[]{"application/zip"}));
        layout.addView(importBtn);

        setContentView(layout);
        refreshDriverInfo();
    }

    private void onZipPicked(@Nullable Uri uri) {
        if (uri == null) {
            return;
        }
        try {
            DriverInfo info = installDriverZip(this, uri);
            saveSelectedDriver(this, info);
            refreshDriverInfo();
            Toast.makeText(this, "Driver aktif: " + info.name, Toast.LENGTH_SHORT).show();
        } catch (Exception e) {
            Log.e(TAG, "Gagal mengimpor driver zip", e);
            Toast.makeText(this, "Gagal impor driver: " + e.getMessage(), Toast.LENGTH_LONG).show();
        }
    }

    private void refreshDriverInfo() {
        SharedPreferences prefs = getSharedPreferences(PREFS_NAME, MODE_PRIVATE);
        String name = prefs.getString(KEY_DRIVER_NAME, "System Mali Vulkan Driver (Default)");
        String path = prefs.getString(KEY_DRIVER_SO_PATH, "(bawaan perangkat)");
        driverInfoText.setText("Driver aktif: " + name + "\nPath: " + path);
    }

    @Nullable
    public static String getSelectedDriverLibraryPath(@NonNull Context context) {
        return context.getSharedPreferences(PREFS_NAME, MODE_PRIVATE)
                .getString(KEY_DRIVER_SO_PATH, null);
    }

    public static final class DriverInfo {
        public final String name;
        public final String libraryName;
        public final String libraryAbsolutePath;

        DriverInfo(String name, String libraryName, String libraryAbsolutePath) {
            this.name = name;
            this.libraryName = libraryName;
            this.libraryAbsolutePath = libraryAbsolutePath;
        }
    }

    @NonNull
    public static DriverInfo installDriverZip(@NonNull Context context, @NonNull Uri zipUri)
            throws IOException, JSONException {
        File driversRoot = new File(context.getFilesDir(), "vulkan_drivers");
        if (!driversRoot.exists() && !driversRoot.mkdirs()) {
            throw new IOException("Tidak dapat membuat direktori driver.");
        }

        File stagingDir = new File(driversRoot, "custom_" + System.currentTimeMillis());
        if (!stagingDir.mkdirs()) {
            throw new IOException("Tidak dapat membuat direktori ekstraksi driver.");
        }

        String canonicalStaging = stagingDir.getCanonicalPath() + File.separator;
        String metaJsonText = null;
        File foundSoFallback = null;

        try (InputStream raw = context.getContentResolver().openInputStream(zipUri)) {
            if (raw == null) {
                throw new IOException("Tidak dapat membuka file zip.");
            }
            try (ZipInputStream zis = new ZipInputStream(raw)) {
                ZipEntry entry;
                byte[] buffer = new byte[8192];
                while ((entry = zis.getNextEntry()) != null) {
                    if (entry.isDirectory()) {
                        continue;
                    }
                    File outFile = new File(stagingDir, entry.getName());
                    if (!outFile.getCanonicalPath().startsWith(canonicalStaging)) {
                        throw new SecurityException("Entri zip tidak aman: " + entry.getName());
                    }
                    File parent = outFile.getParentFile();
                    if (parent != null && !parent.exists() && !parent.mkdirs()) {
                        throw new IOException("Gagal membuat folder: " + parent.getName());
                    }

                    if (outFile.getName().equalsIgnoreCase("meta.json")) {
                        ByteArrayOutputStream baos = new ByteArrayOutputStream();
                        int n;
                        while ((n = zis.read(buffer)) != -1) {
                            baos.write(buffer, 0, n);
                        }
                        metaJsonText = baos.toString(StandardCharsets.UTF_8.name());
                        try (FileOutputStream fos = new FileOutputStream(outFile)) {
                            fos.write(baos.toByteArray());
                        }
                    } else {
                        try (FileOutputStream fos = new FileOutputStream(outFile)) {
                            int n;
                            while ((n = zis.read(buffer)) != -1) {
                                fos.write(buffer, 0, n);
                            }
                        }
                        if (outFile.getName().endsWith(".so") && foundSoFallback == null) {
                            foundSoFallback = outFile;
                        }
                    }
                    zis.closeEntry();
                }
            }
        }

        if (metaJsonText == null) {
            throw new IOException("Archive driver wajib memuat meta.json.");
        }

        JSONObject meta = new JSONObject(metaJsonText);
        String name = meta.optString("name", "Custom Vulkan Driver");
        String libraryName = meta.optString("libraryName", "");

        File soFile = libraryName.isEmpty() ? foundSoFallback : new File(stagingDir, libraryName);
        if (soFile == null || !soFile.isFile()) {
            throw new IOException("File library .so yang ditentukan meta.json tidak ditemukan.");
        }

        return new DriverInfo(name, soFile.getName(), soFile.getAbsolutePath());
    }

    private static void saveSelectedDriver(@NonNull Context context, @NonNull DriverInfo info) {
        context.getSharedPreferences(PREFS_NAME, MODE_PRIVATE)
                .edit()
                .putString(KEY_DRIVER_NAME, info.name)
                .putString(KEY_DRIVER_SO_PATH, info.libraryAbsolutePath)
                .apply();
    }
}
