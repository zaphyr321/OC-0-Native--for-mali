package com.octopath0.mali;
import android.app.NativeActivity;
import android.content.*;
import android.net.Uri;
import android.os.*;
import android.provider.*;
import android.widget.*;
import androidx.activity.result.ActivityResultLauncher;
import androidx.activity.result.contract.ActivityResultContracts;
import androidx.appcompat.app.AppCompatActivity;
import java.io.File;
public class SetupActivity extends AppCompatActivity {
    private TextView txtFolder, txtLog;
    private GameFolderScanner.ScanResult scanRes;
    private final ActivityResultLauncher<Uri> picker = registerForActivityResult(new ActivityResultContracts.OpenDocumentTree(), this::onPicked);
    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        ScrollView sv = new ScrollView(this); LinearLayout root = new LinearLayout(this); root.setOrientation(LinearLayout.VERTICAL); root.setPadding(40,40,40,40);
        Button b0 = new Button(this); b0.setText("0. Izinkan Akses Semua File (Wajib)"); b0.setOnClickListener(v -> checkPerm(true));
        txtFolder = new TextView(this); txtFolder.setText("Folder Game: Belum dipilih");
        Button b1 = new Button(this); b1.setText("1. Select Folder Game (Base + Update)"); b1.setOnClickListener(v -> { if (checkPerm(true)) picker.launch(null); });
        Button b2 = new Button(this); b2.setText("2. Custom Driver (PanVK)"); b2.setOnClickListener(v -> startActivity(new Intent(this, DriverActivity.class)));
        Button b3 = new Button(this); b3.setText("3. Start Octopath Traveler 0"); b3.setOnClickListener(v -> launch());
        Button b4 = new Button(this); b4.setText("Salin Log"); b4.setOnClickListener(v -> { ((ClipboardManager)getSystemService(CLIPBOARD_SERVICE)).setPrimaryClip(ClipData.newPlainText("log", txtLog.getText())); Toast.makeText(this,"Tersalin",Toast.LENGTH_SHORT).show(); });
        txtLog = new TextView(this); txtLog.setTextSize(11); txtLog.setBackgroundColor(0xFF111111); txtLog.setTextColor(0xFF00FF66); txtLog.setPadding(16,16,16,16);
        root.addView(b0); root.addView(txtFolder); root.addView(b1); root.addView(b2); root.addView(b3); root.addView(b4); root.addView(txtLog); sv.addView(root); setContentView(sv); checkPerm(false);
    }
    @Override protected void onResume() { super.onResume(); if (txtLog != null) txtLog.setText(FileLogger.getText()); }
    private boolean checkPerm(boolean open) { if (Build.VERSION.SDK_INT >= 30 && !Environment.isExternalStorageManager()) { if (open) startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()))); return false; } return true; }
    private void onPicked(Uri u) {
        if (u == null) return;
        String[] sp = DocumentsContract.getTreeDocumentId(u).split(":");
        File dir = new File(Environment.getExternalStorageDirectory(), sp.length >= 2 ? sp[1] : "");
        FileLogger.setGameDir(dir);
        scanRes = GameFolderScanner.scanUnifiedFolder(dir);
        FileLogger.writeLine("[ui] Scan: " + scanRes.message);
        txtFolder.setText("Folder Game: " + scanRes.message); txtLog.setText(FileLogger.getText());
    }
    private void launch() {
        if (scanRes == null || !scanRes.valid) { FileLogger.writeLine("[ERR] Pilih folder game valid dulu!"); txtLog.setText(FileLogger.getText()); return; }
        try {
            GameFolderScanner.saveRoutes(this, scanRes);
            FileLogger.writeLine("[boot] Memuat libnnsdk & libmain...");
            System.loadLibrary("nnsdk"); System.loadLibrary("main");
            FileLogger.writeLine("[boot] Libs OK, membuka NativeActivity..."); txtLog.setText(FileLogger.getText());
            startActivity(new Intent(this, NativeActivity.class));
        } catch (Throwable t) { FileLogger.writeLine("[CRASH] " + t); txtLog.setText(FileLogger.getText()); }
    }
}
