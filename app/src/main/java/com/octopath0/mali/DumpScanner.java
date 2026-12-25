package com.octopath0.mali;
import android.content.Context;
import java.io.*;
import java.nio.charset.StandardCharsets;
public final class DumpScanner {
    public static final class ScanResult {
        public final boolean valid;
        public final File exefsDir;
        public final File romfsDir;
        public final String message;
        public ScanResult(boolean v, File e, File r, String m) { valid=v; exefsDir=e; romfsDir=r; message=m; }
    }
    public static ScanResult scanFolder(File root) {
        if (root == null || !root.exists() || !root.isDirectory()) return new ScanResult(false, null, null, "Folder tidak valid");
        File exefs = findSubDir(root, "exefs", 2);
        File romfs = findSubDir(root, "romfs", 2);
        if (exefs == null || !new File(exefs, "main").exists()) return new ScanResult(false, exefs, romfs, "Folder exefs atau file main tidak ditemukan");
        if (romfs == null || !romfs.exists()) return new ScanResult(false, exefs, romfs, "Folder romfs tidak ditemukan");
        return new ScanResult(true, exefs, romfs, "Valid: " + root.getName());
    }
    private static File findSubDir(File dir, String target, int depth) {
        if (dir.getName().equalsIgnoreCase(target)) return dir;
        if (depth <= 0) return null;
        File[] list = dir.listFiles();
        if (list != null) for (File f : list) if (f.isDirectory()) { File found = findSubDir(f, target, depth - 1); if (found != null) return found; }
        return null;
    }
    public static void saveRoutes(Context ctx, ScanResult base, ScanResult upd) throws IOException {
        File out = new File(ctx.getFilesDir(), "rutas.txt");
        StringBuilder sb = new StringBuilder();
        sb.append(base.exefsDir.getAbsolutePath()).append("\n");
        sb.append(base.romfsDir.getAbsolutePath()).append("\n");
        if (upd != null && upd.valid) { sb.append(upd.exefsDir.getAbsolutePath()).append("\n").append(upd.romfsDir.getAbsolutePath()).append("\n"); }
        try (FileOutputStream fos = new FileOutputStream(out)) { fos.write(sb.toString().getBytes(StandardCharsets.UTF_8)); }
        FileLogger.writeLine("[fs] rutas.txt disimpan (Update aktif: " + (upd != null && upd.valid) + ")");
    }
}
