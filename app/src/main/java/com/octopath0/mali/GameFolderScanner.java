package com.octopath0.mali;
import android.content.Context;
import java.io.*;
import java.nio.charset.StandardCharsets;
public final class GameFolderScanner {
    public static final class ScanResult {
        public final boolean valid; public final File exefsDir; public final File romfsDir; public final String message;
        public ScanResult(boolean v, File e, File r, String m) { valid=v; exefsDir=e; romfsDir=r; message=m; }
    }
    public static ScanResult scanBaseGame(File root) {
        if (root == null || !root.isDirectory()) return new ScanResult(false, null, null, "Folder Base Game tidak valid");
        File exefs = findSubDir(root, "exefs", 2); File romfs = findSubDir(root, "romfs", 2);
        if (exefs == null || !new File(exefs, "main").exists()) return new ScanResult(false, exefs, romfs, "Base Game wajib punya exefs/main");
        if (romfs == null || !romfs.isDirectory()) return new ScanResult(false, exefs, romfs, "Base Game wajib punya folder romfs");
        return new ScanResult(true, exefs, romfs, "Base OK: " + root.getName());
    }
    public static ScanResult scanUpdateGame(File root) {
        if (root == null || !root.isDirectory()) return new ScanResult(false, null, null, "Folder Update tidak valid");
        File exefs = findSubDir(root, "exefs", 2); File romfs = findSubDir(root, "romfs", 2);
        boolean hasExe = (exefs != null && new File(exefs, "main").exists()); boolean hasRom = (romfs != null && romfs.isDirectory());
        if (!hasExe && !hasRom) return new ScanResult(false, exefs, romfs, "Folder Update tidak berisi exefs maupun romfs");
        return new ScanResult(true, hasExe ? exefs : null, hasRom ? romfs : null, "Update OK: " + root.getName());
    }
    private static File findSubDir(File dir, String target, int depth) {
        if (dir.getName().equalsIgnoreCase(target)) return dir; if (depth <= 0) return null;
        File[] list = dir.listFiles(); if (list != null) for (File f : list) if (f.isDirectory()) { File found = findSubDir(f, target, depth - 1); if (found != null) return found; }
        return null;
    }
    public static void saveRoutes(Context ctx, ScanResult base, ScanResult upd) throws IOException {
        File out = new File(ctx.getFilesDir(), "rutas.txt"); StringBuilder sb = new StringBuilder();
        sb.append("BASE_EXEFS=").append(base.exefsDir.getAbsolutePath()).append("\n");
        sb.append("BASE_ROMFS=").append(base.romfsDir.getAbsolutePath()).append("\n");
        if (upd != null && upd.valid) {
            if (upd.exefsDir != null) sb.append("UPD_EXEFS=").append(upd.exefsDir.getAbsolutePath()).append("\n");
            if (upd.romfsDir != null) sb.append("UPD_ROMFS=").append(upd.romfsDir.getAbsolutePath()).append("\n");
        }
        try (FileOutputStream fos = new FileOutputStream(out)) { fos.write(sb.toString().getBytes(StandardCharsets.UTF_8)); }
        FileLogger.writeLine("[fs] Konfigurasi Base + Update disimpan ke rutas.txt");
    }
}
