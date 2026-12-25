package com.octopath0.mali;
import android.app.NativeActivity;
import android.content.Intent;
import android.net.Uri;
import android.os.*;
import android.provider.*;
import android.widget.*;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import java.io.File;
public class SetupActivity extends AppCompatActivity {
    private TextView txtFolder, txtStatus;
    private GameFolderScanner.ScanResult scanRes;
    private final ActivityResultLauncher<Uri> folderPicker = registerForActivityResult(new ActivityResultContracts.OpenDocumentTree(), this::onFolderPicked);
    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        FileLogger.init(this);
        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this); root.setOrientation(LinearLayout.VERTICAL); root.setPadding(40, 40, 40, 40);
        Button btnPerm = new Button(this); btnPerm.setText("0. Izinkan Akses Semua File (Wajib)");
        btnPerm.setOnClickListener(v -> ensureStoragePerm(true));
        txtFolder = new TextView(this); txtFolder.setText("Folder Game (Base + Update): Belum dipilih");
        Button btnPick = new Button(this); btnPick.setText("1. Select Folder Game (Base + Update)");
        btnPick.setOnClickListener(v -> { if (ensureStoragePerm(true)) folderPicker.launch(null); });
        Button btnDriver = new Button(this); btnDriver.setText("2. Custom GPU Driver (PanVK)");
        btnDriver.setOnClickListener(v -> startActivity(new Intent(this, DriverActivity.class)));
        txtStatus = new TextView(this); txtStatus.setText("Pilih 1 folder induk yang berisi Base & Update.");
        Button btnLaunch = new Button(this); btnLaunch.setText("3. Start Octopath Traveler 0");
        btnLaunch.setOnClickListener(v -> launchGame());
        root.addView(btnPerm); root.addView(txtFolder); root.addView(btnPick); root.addView(btnDriver); root.addView(txtStatus); root.addView(btnLaunch);
        scroll.addView(root); setContentView(scroll);
        ensureStoragePerm(false);
    }
    private boolean ensureStoragePerm(boolean openSettings) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && !Environment.isExternalStorageManager()) {
            if (openSettings) startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
            return false;
        }
        return true;
    }
    private void onFolderPicked(Uri treeUri) {
        if (treeUri == null) return;
        File dir = resolveTreeUriToFile(treeUri);
        FileLogger.writeLine("[ui] Folder dipilih: " + (dir != null ? dir.getAbsolutePath() : "null"));
        scanRes = GameFolderScanner.scanUnifiedFolder(dir);
        FileLogger.writeLine("[ui] Hasil scan: " + scanRes.message);
        txtFolder.setText("Folder Game: " + scanRes.message);
        txtStatus.setText(scanRes.message);
    }
    private File resolveTreeUriToFile(Uri treeUri) {
        String docId = DocumentsContract.getTreeDocumentId(treeUri); String[] split = docId.split(":");
        return new File(Environment.getExternalStorageDirectory(), split.length >= 2 ? split[1] : "");
    }
    private void launchGame() {
        if (scanRes == null || !scanRes.valid) { txtStatus.setText("Error: Pilih folder game yang valid dulu!"); return; }
        try {
            GameFolderScanner.saveRoutes(this, scanRes);
            String drv = DriverActivity.getSelectedDriverLibraryPath(this);
            FileLogger.writeLine("[boot] Start ditekan. Driver: " + (drv.isEmpty() ? "Sistem Mali" : drv));
            Intent intent = new Intent(this, NativeActivity.class);
            intent.putExtra("rutas_path", new File(getFilesDir(), "rutas.txt").getAbsolutePath());
            System.loadLibrary("nnsdk"); System.loadLibrary("main"); FileLogger.writeLine("[boot] Native libs loaded OK"); refreshLog(); startActivity(intent);
        } catch (Exception e) { FileLogger.writeLine("[ERR] " + e); txtStatus.setText("Error: " + e.getMessage()); }
    }
}
