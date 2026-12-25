package com.octopath0.mali;
import android.content.Context;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
public final class GameFolderScanner {
    public static final class ScanResult {
        public final boolean valid; public final List<File> exefsDirs = new ArrayList<>(); public final List<File> romfsDirs = new ArrayList<>(); public final String message;
        public ScanResult(boolean v, List<File> e, List<File> r, String m) { valid=v; if(e!=null)exefsDirs.addAll(e); if(r!=null)romfsDirs.addAll(r); message=m; }
    }
    public static ScanResult scanUnifiedFolder(File root) {
        if (root == null || !root.isDirectory()) return new ScanResult(false, null, null, "Folder tidak valid");
        List<File> exes = new ArrayList<>(); List<File> roms = new ArrayList<>();
        collectDirs(root, exes, roms, 3);
        exes.sort((a, b) -> Boolean.compare(a.getParentFile().getName().toLowerCase().contains("upd"), b.getParentFile().getName().toLowerCase().contains("upd")));
        roms.sort((a, b) -> Boolean.compare(a.getParentFile().getName().toLowerCase().contains("upd"), b.getParentFile().getName().toLowerCase().contains("upd")));
        if (exes.isEmpty() || roms.isEmpty()) return new ScanResult(false, exes, roms, "Tidak lengkap (exefs=" + exes.size() + ", romfs=" + roms.size() + ")");
        return new ScanResult(true, exes, roms, "Terdeteksi! exefs=" + exes.size() + ", romfs=" + roms.size());
    }
    private static void collectDirs(File dir, List<File> exes, List<File> roms, int depth) {
        if (dir.getName().equalsIgnoreCase("exefs") && new File(dir, "main").exists()) { exes.add(dir); return; }
        if (dir.getName().equalsIgnoreCase("romfs")) { roms.add(dir); return; }
        if (depth <= 0) return;
        File[] list = dir.listFiles(); if (list != null) for (File f : list) if (f.isDirectory()) collectDirs(f, exes, roms, depth - 1);
    }
    public static void saveRoutes(Context ctx, ScanResult res) throws IOException {
        File out = new File(ctx.getFilesDir(), "rutas.txt"); StringBuilder sb = new StringBuilder();
        sb.append("LOG_FILE=").append(new File(res.exefsDirs.get(0).getParentFile(), "octopath0_log.txt").getAbsolutePath()).append("\n"); sb.append(res.exefsDirs.get(0).getAbsolutePath()).append("\n");
        sb.append(res.romfsDirs.get(0).getAbsolutePath()).append("\n");
        if (res.exefsDirs.size() > 1) sb.append("UPD_EXEFS=").append(res.exefsDirs.get(res.exefsDirs.size()-1).getAbsolutePath()).append("\n");
        if (res.romfsDirs.size() > 1) sb.append("UPD_ROMFS=").append(res.romfsDirs.get(res.romfsDirs.size()-1).getAbsolutePath()).append("\n");
        try (FileOutputStream fos = new FileOutputStream(out)) { fos.write(sb.toString().getBytes(StandardCharsets.UTF_8)); }
        FileLogger.writeLine("[fs] rutas.txt ditulis:\n" + sb.toString().trim());
    }
}
