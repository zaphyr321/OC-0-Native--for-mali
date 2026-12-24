package com.octopath0.mali;

import android.app.NativeActivity;
import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.appcompat.app.AppCompatActivity;

import java.io.File;

/**
 * Activity awal Octopath Traveler 0 (01005270232F2000):
 *  1. Meminta izin MANAGE_EXTERNAL_STORAGE (Android 11+ / Min SDK 30).
 *  2. Memindai folder dump melalui DumpScanner (validasi exefs & romfs).
 *  3. Menyimpan path tervalidasi ke {@code getFilesDir()/rutas.txt} untuk nn::fs.
 *  4. Membuka NativeActivity (libmain.so).
 */
public class SetupActivity extends AppCompatActivity {

    public static final String EXTRA_DUMP_PATH   = "com.octopath0.mali.EXTRA_DUMP_PATH";
    public static final String EXTRA_RUTAS_PATH  = "com.octopath0.mali.EXTRA_RUTAS_PATH";
    public static final String EXTRA_CACHE_PATH  = "com.octopath0.mali.EXTRA_CACHE_PATH";
    public static final String EXTRA_DRIVER_PATH = "com.octopath0.mali.EXTRA_DRIVER_PATH";

    public static final String RUTAS_FILE_NAME = "rutas.txt";

    private TextView               statusText;
    private EditText               pathInput;
    private Button                 launchButton;
    private File                   rutasFile;
    private DumpScanner.ScanResult lastScanResult;

    static {
        System.loadLibrary("nnsdk");
        System.loadLibrary("main");
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        FileLogger.init();

        rutasFile = new File(getFilesDir(), RUTAS_FILE_NAME);

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        int pad = (int) (20 * getResources().getDisplayMetrics().density);
        layout.setPadding(pad, pad, pad, pad);
        layout.setLayoutParams(new ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
        ));

        TextView title = new TextView(this);
        title.setText(getString(R.string.app_name) + " (" + DumpScanner.EXPECTED_TITLE_ID_HEX + ")");
        title.setTextSize(20f);
        layout.addView(title);

        pathInput = new EditText(this);
        File defaultDir = new File(Environment.getExternalStorageDirectory(), "Octopath0/dump");
        pathInput.setText(defaultDir.getAbsolutePath());
        pathInput.setSingleLine(true);
        layout.addView(pathInput);

        statusText = new TextView(this);
        statusText.setPadding(0, pad / 2, 0, pad / 2);
        layout.addView(statusText);

        Button grantBtn = new Button(this);
        grantBtn.setText(R.string.setup_grant_storage);
        grantBtn.setOnClickListener(v -> requestManageExternalStorage());
        layout.addView(grantBtn);

        Button scanBtn = new Button(this);
        scanBtn.setText(R.string.setup_scan_dump);
        scanBtn.setOnClickListener(v -> scanSelectedOrDefault());
        layout.addView(scanBtn);

        Button driverBtn = new Button(this);
        driverBtn.setText(R.string.setup_open_drivers);
        driverBtn.setOnClickListener(v ->
                startActivity(new Intent(this, DriverActivity.class)));
        layout.addView(driverBtn);

        launchButton = new Button(this);
        launchButton.setText(R.string.setup_launch);
        launchButton.setEnabled(false);
        launchButton.setOnClickListener(v -> launchGame());
        layout.addView(launchButton);

        setContentView(layout);
        updateStorageStatus();
    }

    @Override
    protected void onResume() {
        super.onResume();
        updateStorageStatus();
    }

    private boolean hasAllFilesPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            return Environment.isExternalStorageManager();
        }
        return true;
    }

    private void requestManageExternalStorage() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && !Environment.isExternalStorageManager()) {
            Intent intent = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION);
            intent.setData(Uri.parse("package:" + getPackageName()));
            startActivity(intent);
        } else {
            Toast.makeText(this, "Izin akses seluruh penyimpanan sudah aktif.", Toast.LENGTH_SHORT).show();
        }
    }

    private void updateStorageStatus() {
        if (!hasAllFilesPermission()) {
            statusText.setText(
                    "Izin MANAGE_EXTERNAL_STORAGE diperlukan untuk membaca dump Octopath Traveler 0.\n"
                            + "File konfigurasi path: " + rutasFile.getAbsolutePath()
            );
            launchButton.setEnabled(false);
            return;
        }
        scanSelectedOrDefault();
    }

    private void scanSelectedOrDefault() {
        String customText = pathInput.getText().toString().trim();
        DumpScanner.ScanResult result;
        if (!customText.isEmpty()) {
            File target = new File(customText);
            result = DumpScanner.scan(target);
            if (!result.valid) {
                DumpScanner.ScanResult fallback =
                        DumpScanner.scanDefaultCandidates(Environment.getExternalStorageDirectory());
                if (fallback.valid) {
                    result = fallback;
                    if (fallback.rootDir != null) {
                        pathInput.setText(fallback.rootDir.getAbsolutePath());
                    }
                }
            }
        } else {
            result = DumpScanner.scanDefaultCandidates(Environment.getExternalStorageDirectory());
        }

        lastScanResult = result;
        StringBuilder sb = new StringBuilder();
        if (result.rootDir != null) {
            sb.append("Folder: ").append(result.rootDir.getAbsolutePath()).append('\n');
        }
        sb.append(result.toSummaryString());

        if (result.valid) {
            boolean saved = DumpScanner.writeRutasFile(rutasFile, result);
            sb.append("\nrutas.txt: ").append(saved ? rutasFile.getAbsolutePath() : "GAGAL MENYIMPAN");
            launchButton.setEnabled(saved);
        } else {
            launchButton.setEnabled(false);
        }

        statusText.setText(sb.toString());
    }

    private void launchGame() {
        if (lastScanResult == null || !lastScanResult.valid || lastScanResult.rootDir == null) {
            Toast.makeText(this, "Dump Octopath Traveler 0 belum valid.", Toast.LENGTH_SHORT).show();
            return;
        }
        if (!DumpScanner.writeRutasFile(rutasFile, lastScanResult)) {
            Toast.makeText(this, "Gagal menyimpan rutas.txt.", Toast.LENGTH_LONG).show();
            return;
        }

        Intent intent = new Intent(this, NativeActivity.class);
        intent.putExtra(EXTRA_DUMP_PATH, lastScanResult.rootDir.getAbsolutePath());
        intent.putExtra(EXTRA_RUTAS_PATH, rutasFile.getAbsolutePath());
        intent.putExtra(EXTRA_CACHE_PATH, getCacheDir().getAbsolutePath());

        String selectedDriver = DriverActivity.getSelectedDriverLibraryPath(this);
        if (selectedDriver != null) {
            intent.putExtra(EXTRA_DRIVER_PATH, selectedDriver);
        }
        startActivity(intent);
    }
}

