package com.octopath0.mali;
import android.app.NativeActivity;
import android.content.Intent;
import android.net.Uri;
import android.os.*;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.widget.*;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import java.io.File;
public class SetupActivity extends AppCompatActivity {
    private TextView txtBase, txtUpdate, txtStatus;
    private GameFolderScanner.ScanResult baseRes, updateRes;
    private final ActivityResultLauncher<Uri> basePicker = registerForActivityResult(
        new ActivityResultContracts.OpenDocumentTree(), uri -> onFolderPicked(uri, false));
    private final ActivityResultLauncher<Uri> updatePicker = registerForActivityResult(
        new ActivityResultContracts.OpenDocumentTree(), uri -> onFolderPicked(uri, true));
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        FileLogger.init();
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(48, 48, 48, 48);
        txtBase = new TextView(this); txtBase.setText("Base Game: Belum dipilih");
        Button btnBase = new Button(this); btnBase.setText("1. Select Folder Base Game");
        btnBase.setOnClickListener(v -> { if (ensureStoragePerm()) basePicker.launch(null); });
        txtUpdate = new TextView(this); txtUpdate.setText("Update/Patch: Opsional (Belum dipilih)");
        Button btnUpd = new Button(this); btnUpd.setText("2. Select Folder Update (Opsional)");
        btnUpd.setOnClickListener(v -> { if (ensureStoragePerm()) updatePicker.launch(null); });
        Button btnDriver = new Button(this); btnDriver.setText("3. Custom GPU Driver (PanVK)");
        btnDriver.setOnClickListener(v -> startActivity(new Intent(this, DriverActivity.class)));
        txtStatus = new TextView(this); txtStatus.setText("Pilih folder game yang berisi exefs & romfs.");
        Button btnLaunch = new Button(this); btnLaunch.setText("4. Jalankan Octopath Traveler 0");
        btnLaunch.setOnClickListener(v -> launchGame());
        root.addView(txtBase); root.addView(btnBase);
        root.addView(txtUpdate); root.addView(btnUpd);
        root.addView(btnDriver); root.addView(txtStatus); root.addView(btnLaunch);
        setContentView(root);
    }
    private boolean ensureStoragePerm() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && !Environment.isExternalStorageManager()) {
            Intent i = new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()));
            startActivity(i); return false;
        }
        return true;
    }
    private void onFolderPicked(Uri treeUri, boolean isUpdate) {
        if (treeUri == null) return;
        File dir = resolveTreeUriToFile(treeUri);
        GameFolderScanner.ScanResult res = (!isUpdate ? GameFolderScanner.scanBaseGame(dir) : GameFolderScanner.scanUpdateGame(dir));
        if (!isUpdate) {
            baseRes = res;
            txtBase.setText("Base Game: " + res.message + (dir != null ? " (" + dir.getAbsolutePath() + ")" : ""));
        } else {
            updateRes = res;
            txtUpdate.setText("Update/Patch: " + res.message + (dir != null ? " (" + dir.getAbsolutePath() + ")" : ""));
        }
    }
    private File resolveTreeUriToFile(Uri treeUri) {
        String docId = DocumentsContract.getTreeDocumentId(treeUri);
        String[] split = docId.split(":");
        if (split.length >= 2 && "primary".equalsIgnoreCase(split[0])) {
            return new File(Environment.getExternalStorageDirectory(), split[1]);
        }
        return new File(Environment.getExternalStorageDirectory(), split.length > 1 ? split[1] : "");
    }
    private void launchGame() {
        if (baseRes == null || !baseRes.valid) { txtStatus.setText("Error: Pilih folder Base Game yang valid dulu!"); return; }
        try {
            GameFolderScanner.saveRoutes(this, baseRes, updateRes);
            String drv = DriverActivity.getSelectedDriverLibraryPath(this);
            FileLogger.writeLine("[boot] Meluncurkan NativeActivity. Driver: " + (drv.isEmpty() ? "Sistem Mali" : drv));
            startActivity(new Intent(this, NativeActivity.class));
        } catch (Exception e) { txtStatus.setText("Gagal menyimpan konfigurasi: " + e.getMessage()); }
    }
}