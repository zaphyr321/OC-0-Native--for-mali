package com.octopath0.mali;

import android.util.Log;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Deque;
import java.util.List;
import java.util.Locale;

/**
 * Validator struktur dump Nintendo Switch untuk Octopath Traveler 0
 * (Title ID: 01005270232F2000, Unreal Engine 5.4.2).
 *
 * Struktur yang divalidasi:
 *   <rootDir>/
 *     ├── exefs/
 *     │   ├── main        (NSO0 binary)
 *     │   └── main.npdm   (META descriptor, ACI0 Title ID check)
 *     └── romfs/
 *         ├── .../*.pak
 *         ├── .../*.utoc  (UE5 IoStore Table of Contents)
 *         └── .../*.ucas  (opsional, pasangan .utoc)
 */
public final class DumpScanner {

    private static final String TAG = "Octopath0DumpScanner";

    public static final String EXPECTED_TITLE_ID_HEX = "01005270232F2000";
    public static final long EXPECTED_TITLE_ID = 0x01005270232F2000L;

    private static final byte[] NSO0_MAGIC = new byte[]{'N', 'S', 'O', '0'};
    private static final byte[] META_MAGIC = new byte[]{'M', 'E', 'T', 'A'};
    private static final byte[] ACI0_MAGIC = new byte[]{'A', 'C', 'I', '0'};

    private static final long MIN_MAIN_SIZE_BYTES = 1024L * 1024L;     // >= 1 MiB
    private static final long MIN_NPDM_SIZE_BYTES = 0x80L;             // minimal META header
    private static final long MAX_SCAN_DEPTH = 6;
    private static final int MAX_FILES_RECORDED = 256;

    private DumpScanner() {
    }

    /**
     * Status hasil validasi dump.
     */
    public enum Status {
        VALID,
        INVALID_ROOT_DIR,
        MISSING_EXEFS,
        MISSING_MAIN,
        INVALID_MAIN_NSO,
        MISSING_NPDM,
        INVALID_NPDM,
        TITLE_ID_MISMATCH,
        MISSING_ROMFS,
        MISSING_UE_ARCHIVES
    }

    /**
     * Hasil detail pemindaian folder dump Octopath Traveler 0.
     */
    public static final class ScanResult {
        public final boolean valid;
        @NonNull
        public final Status status;
        @NonNull
        public final String message;
        @Nullable
        public final File rootDir;
        @Nullable
        public final File exefsDir;
        @Nullable
        public final File romfsDir;
        @Nullable
        public final File mainFile;
        @Nullable
        public final File npdmFile;
        @Nullable
        public final String detectedTitleIdHex;
        public final long mainSizeBytes;
        public final long romfsTotalBytes;
        public final int pakCount;
        public final int utocCount;
        public final int ucasCount;
        @NonNull
        public final List<String> pakFiles;
        @NonNull
        public final List<String> utocFiles;
        @NonNull
        public final List<String> warnings;

        ScanResult(
                boolean valid,
                @NonNull Status status,
                @NonNull String message,
                @Nullable File rootDir,
                @Nullable File exefsDir,
                @Nullable File romfsDir,
                @Nullable File mainFile,
                @Nullable File npdmFile,
                @Nullable String detectedTitleIdHex,
                long mainSizeBytes,
                long romfsTotalBytes,
                int pakCount,
                int utocCount,
                int ucasCount,
                @NonNull List<String> pakFiles,
                @NonNull List<String> utocFiles,
                @NonNull List<String> warnings
        ) {
            this.valid = valid;
            this.status = status;
            this.message = message;
            this.rootDir = rootDir;
            this.exefsDir = exefsDir;
            this.romfsDir = romfsDir;
            this.mainFile = mainFile;
            this.npdmFile = npdmFile;
            this.detectedTitleIdHex = detectedTitleIdHex;
            this.mainSizeBytes = mainSizeBytes;
            this.romfsTotalBytes = romfsTotalBytes;
            this.pakCount = pakCount;
            this.utocCount = utocCount;
            this.ucasCount = ucasCount;
            this.pakFiles = Collections.unmodifiableList(pakFiles);
            this.utocFiles = Collections.unmodifiableList(utocFiles);
            this.warnings = Collections.unmodifiableList(warnings);
        }

        @NonNull
        public String toSummaryString() {
            StringBuilder sb = new StringBuilder();
            sb.append("Status: ").append(status.name())
                    .append(" (valid=").append(valid).append(")\n");
            sb.append("Pesan: ").append(message).append('\n');
            if (detectedTitleIdHex != null) {
                sb.append("Title ID: ").append(detectedTitleIdHex).append('\n');
            }
            if (mainSizeBytes > 0) {
                sb.append(String.format(Locale.US, "exefs/main: %.2f MiB\n",
                        mainSizeBytes / (1024.0 * 1024.0)));
            }
            sb.append(String.format(Locale.US,
                    "romfs: %.2f MiB (.pak=%d, .utoc=%d, .ucas=%d)",
                    romfsTotalBytes / (1024.0 * 1024.0),
                    pakCount, utocCount, ucasCount));
            if (!warnings.isEmpty()) {
                sb.append("\nPeringatan:");
                for (String w : warnings) {
                    sb.append("\n - ").append(w);
                }
            }
            return sb.toString();
        }
    }

    /**
     * Memindai dan memvalidasi direktori dump Octopath Traveler 0 secara lengkap.
     *
     * @param rootDir direktori induk yang memuat folder {@code exefs} dan {@code romfs}.
     * @return {@link ScanResult} berisi status, daftar arsip UE5, Title ID, dan peringatan.
     */
    @NonNull
    public static ScanResult scan(@Nullable File rootDir) {
        return scan(rootDir, true);
    }

    /**
     * Memindai dan memvalidasi direktori dump dengan opsi penegakan Title ID ketat.
     *
     * @param rootDir             direktori induk yang memuat {@code exefs} dan {@code romfs}.
     * @param enforceTitleIdMatch jika true, Title ID di {@code main.npdm} harus sama dengan
     *                            {@link #EXPECTED_TITLE_ID_HEX}.
     */
    @NonNull
    public static ScanResult scan(@Nullable File rootDir, boolean enforceTitleIdMatch) {
        List<String> warnings = new ArrayList<>();
        List<String> pakFiles = new ArrayList<>();
        List<String> utocFiles = new ArrayList<>();

        if (rootDir == null || !rootDir.exists() || !rootDir.isDirectory()) {
            return fail(Status.INVALID_ROOT_DIR,
                    "Direktori dump tidak ditemukan atau bukan folder valid.",
                    rootDir, null, null, null, null, null, 0, warnings);
        }

        // 1. Cari folder exefs (case-insensitive)
        File exefsDir = findChildDirectory(rootDir, "exefs");
        if (exefsDir == null) {
            return fail(Status.MISSING_EXEFS,
                    "Folder 'exefs' tidak ditemukan di dalam " + rootDir.getAbsolutePath(),
                    rootDir, null, null, null, null, null, 0, warnings);
        }

        // 2. Validasi exefs/main (NSO0 executable)
        File mainFile = findChildFile(exefsDir, "main");
        if (mainFile == null || !mainFile.isFile()) {
            return fail(Status.MISSING_MAIN,
                    "File executable 'exefs/main' tidak ditemukan.",
                    rootDir, exefsDir, null, null, null, null, 0, warnings);
        }

        long mainSize = mainFile.length();
        if (!hasMagic(mainFile, 0, NSO0_MAGIC)) {
            return fail(Status.INVALID_MAIN_NSO,
                    "File 'exefs/main' bukan binary NSO0 Switch yang valid.",
                    rootDir, exefsDir, null, mainFile, null, null, mainSize, warnings);
        }
        if (mainSize < MIN_MAIN_SIZE_BYTES) {
            warnings.add("Ukuran exefs/main relatif kecil (" + mainSize + " byte) untuk UE 5.4.2.");
        }

        // 3. Validasi exefs/main.npdm (META header & ACI0 Title ID)
        File npdmFile = findChildFile(exefsDir, "main.npdm");
        if (npdmFile == null || !npdmFile.isFile()) {
            return fail(Status.MISSING_NPDM,
                    "File metadata 'exefs/main.npdm' tidak ditemukan.",
                    rootDir, exefsDir, null, mainFile, null, null, mainSize, warnings);
        }
        if (npdmFile.length() < MIN_NPDM_SIZE_BYTES || !hasMagic(npdmFile, 0, META_MAGIC)) {
            return fail(Status.INVALID_NPDM,
                    "File 'exefs/main.npdm' tidak memiliki header META yang valid.",
                    rootDir, exefsDir, null, mainFile, npdmFile, null, mainSize, warnings);
        }

        String detectedTitleId = readNpdmTitleIdHex(npdmFile);
        if (detectedTitleId == null) {
            warnings.add("Tidak dapat membaca ACI0 Title ID dari main.npdm.");
        } else if (!EXPECTED_TITLE_ID_HEX.equalsIgnoreCase(detectedTitleId)) {
            String msg = "Title ID tidak cocok: ditemukan " + detectedTitleId
                    + ", seharusnya " + EXPECTED_TITLE_ID_HEX + " (Octopath Traveler 0).";
            if (enforceTitleIdMatch) {
                return fail(Status.TITLE_ID_MISMATCH, msg,
                        rootDir, exefsDir, null, mainFile, npdmFile,
                        detectedTitleId, mainSize, warnings);
            }
            warnings.add(msg);
        }

        // Cek file Pendukung ExeFS opsional (sdk, rtld, subsdk*)
        if (findChildFile(exefsDir, "rtld") == null) {
            warnings.add("exefs/rtld tidak ditemukan (opsional jika loader internal aktif).");
        }
        if (findChildFile(exefsDir, "sdk") == null) {
            warnings.add("exefs/sdk tidak ditemukan; libnnsdk.so akan menangani seluruh panggilan nn::*.");
        }

        // 4. Cari folder romfs (case-insensitive)
        File romfsDir = findChildDirectory(rootDir, "romfs");
        if (romfsDir == null) {
            return fail(Status.MISSING_ROMFS,
                    "Folder 'romfs' tidak ditemukan di dalam " + rootDir.getAbsolutePath(),
                    rootDir, exefsDir, null, mainFile, npdmFile,
                    detectedTitleId, mainSize, warnings);
        }

        // 5. Pindai arsip Unreal Engine 5.4.2 (.pak / .utoc / .ucas) di dalam romfs
        RomfsScanStats stats = scanRomfsArchives(romfsDir, pakFiles, utocFiles);
        if (stats.pakCount == 0 && stats.utocCount == 0) {
            return new ScanResult(
                    false,
                    Status.MISSING_UE_ARCHIVES,
                    "Folder 'romfs' tidak berisi arsip Unreal Engine (.pak atau .utoc).",
                    rootDir, exefsDir, romfsDir, mainFile, npdmFile,
                    detectedTitleId, mainSize, stats.totalBytes,
                    stats.pakCount, stats.utocCount, stats.ucasCount,
                    pakFiles, utocFiles, warnings
            );
        }

        if (stats.utocCount > 0 && stats.ucasCount == 0) {
            warnings.add("Ditemukan " + stats.utocCount
                    + " file .utoc tetapi tidak ada pasangan .ucas (IoStore data).");
        }
        if (stats.pakCount == 0) {
            warnings.add("Tidak ditemukan file .pak (hanya IoStore .utoc).");
        }
        if (stats.utocCount == 0) {
            warnings.add("Tidak ditemukan file .utoc (hanya arsip .pak klasik).");
        }

        String okMessage = String.format(Locale.US,
                "Dump Octopath Traveler 0 valid (Title ID: %s, .pak=%d, .utoc=%d, .ucas=%d).",
                detectedTitleId != null ? detectedTitleId : EXPECTED_TITLE_ID_HEX,
                stats.pakCount, stats.utocCount, stats.ucasCount);
        Log.i(TAG, okMessage);

        return new ScanResult(
                true,
                Status.VALID,
                okMessage,
                rootDir, exefsDir, romfsDir, mainFile, npdmFile,
                detectedTitleId, mainSize, stats.totalBytes,
                stats.pakCount, stats.utocCount, stats.ucasCount,
                pakFiles, utocFiles, warnings
        );
    }

    /**
     * Memindai beberapa lokasi umum penyimpanan dump pada perangkat Android
     * dan mengembalikan hasil valid pertama (atau hasil terakhir bila belum valid).
     */
    @NonNull
    public static ScanResult scanDefaultCandidates(@NonNull File externalRoot) {
        File[] candidates = new File[]{
                new File(externalRoot, "Octopath0/dump"),
                new File(externalRoot, "Octopath0"),
                new File(externalRoot, "Games/Octopath0"),
                new File(externalRoot, "Switch/" + EXPECTED_TITLE_ID_HEX),
                new File(externalRoot, "Download/Octopath0")
        };

        ScanResult firstFailure = null;
        for (File dir : candidates) {
            if (!dir.exists() || !dir.isDirectory()) {
                continue;
            }
            ScanResult res = scan(dir);
            if (res.valid) {
                return res;
            }
            if (firstFailure == null) {
                firstFailure = res;
            }
        }
        return firstFailure != null ? firstFailure : scan(candidates[0]);
    }

    /**
     * Menyimpan path romfs dan exefs tervalidasi ke {@code rutas.txt}
     * untuk dibaca oleh {@code nn::fs::MountFromRutasFile()} di libnnsdk.so.
     */
    public static boolean writeRutasFile(@NonNull File rutasFile, @NonNull ScanResult result) {
        if (!result.valid || result.romfsDir == null || result.exefsDir == null) {
            Log.w(TAG, "writeRutasFile dibatalkan: hasil pemindaian belum valid.");
            return false;
        }
        File parent = rutasFile.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs()) {
            Log.w(TAG, "Gagal membuat folder induk rutas.txt: " + parent.getAbsolutePath());
            return false;
        }

        StringBuilder content = new StringBuilder();
        content.append("# Octopath Traveler 0 (").append(EXPECTED_TITLE_ID_HEX).append(")\n");
        if (result.rootDir != null) {
            content.append("root=").append(result.rootDir.getAbsolutePath()).append('\n');
        }
        content.append("romfs=").append(result.romfsDir.getAbsolutePath()).append('\n');
        content.append("exefs=").append(result.exefsDir.getAbsolutePath()).append('\n');
        content.append("title_id=")
                .append(result.detectedTitleIdHex != null ? result.detectedTitleIdHex : EXPECTED_TITLE_ID_HEX)
                .append('\n');

        File tmpFile = new File(rutasFile.getAbsolutePath() + ".tmp");
        try (FileOutputStream fos = new FileOutputStream(tmpFile, false)) {
            fos.write(content.toString().getBytes(StandardCharsets.UTF_8));
            fos.flush();
        } catch (IOException e) {
            Log.e(TAG, "Gagal menulis rutas.txt: " + e.getMessage());
            return false;
        }

        if (rutasFile.exists() && !rutasFile.delete()) {
            Log.w(TAG, "Tidak dapat mengganti rutas.txt lama.");
        }
        boolean renamed = tmpFile.renameTo(rutasFile);
        if (renamed) {
            Log.i(TAG, "rutas.txt disimpan ke: " + rutasFile.getAbsolutePath());
        }
        return renamed;
    }

    /**
     * Membaca Program ID (Title ID) 64-bit dari section ACI0 di dalam {@code main.npdm}.
     * Format META Switch:
     *   offset 0x70 (uint32 LE): aci_offset
     *   offset 0x74 (uint32 LE): aci_size
     * Format ACI0:
     *   offset 0x00 (4 bytes): magic "ACI0"
     *   offset 0x10 (uint64 LE): program_id (Title ID)
     */
    @Nullable
    static String readNpdmTitleIdHex(@NonNull File npdmFile) {
        try (FileInputStream fis = new FileInputStream(npdmFile)) {
            long fileSize = npdmFile.length();
            if (fileSize < 0x80L) {
                return null;
            }
            byte[] header = new byte[0x80];
            if (readFully(fis, header) != header.length) {
                return null;
            }
            ByteBuffer metaBuf = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
            if (header[0] != META_MAGIC[0] || header[1] != META_MAGIC[1]
                    || header[2] != META_MAGIC[2] || header[3] != META_MAGIC[3]) {
                return null;
            }

            long aciOffset = Integer.toUnsignedLong(metaBuf.getInt(0x70));
            long aciSize = Integer.toUnsignedLong(metaBuf.getInt(0x74));
            if (aciSize < 0x18L || aciOffset < 0x80L || aciOffset + 0x18L > fileSize) {
                return null;
            }

            long remainingToSkip = aciOffset - header.length;
            while (remainingToSkip > 0) {
                long skipped = fis.skip(remainingToSkip);
                if (skipped <= 0) {
                    return null;
                }
                remainingToSkip -= skipped;
            }

            byte[] aciHeader = new byte[0x18];
            if (readFully(fis, aciHeader) != aciHeader.length) {
                return null;
            }
            if (aciHeader[0] != ACI0_MAGIC[0] || aciHeader[1] != ACI0_MAGIC[1]
                    || aciHeader[2] != ACI0_MAGIC[2] || aciHeader[3] != ACI0_MAGIC[3]) {
                return null;
            }

            long programId = ByteBuffer.wrap(aciHeader).order(ByteOrder.LITTLE_ENDIAN).getLong(0x10);
            return String.format(Locale.US, "%016X", programId);
        } catch (IOException e) {
            Log.w(TAG, "Gagal membaca Title ID dari main.npdm: " + e.getMessage());
            return null;
        }
    }

    private static final class RomfsScanStats {
        long totalBytes;
        int pakCount;
        int utocCount;
        int ucasCount;
    }

    private static final class DirEntry {
        final File dir;
        final int depth;

        DirEntry(File dir, int depth) {
            this.dir = dir;
            this.depth = depth;
        }
    }

    private static RomfsScanStats scanRomfsArchives(
            @NonNull File romfsDir,
            @NonNull List<String> pakFiles,
            @NonNull List<String> utocFiles
    ) {
        RomfsScanStats stats = new RomfsScanStats();
        String basePath = romfsDir.getAbsolutePath();
        Deque<DirEntry> queue = new ArrayDeque<>();
        queue.add(new DirEntry(romfsDir, 0));

        while (!queue.isEmpty()) {
            DirEntry current = queue.poll();
            if (current == null || current.depth > MAX_SCAN_DEPTH) {
                continue;
            }
            File[] children = current.dir.listFiles();
            if (children == null) {
                continue;
            }
            for (File child : children) {
                if (child.isDirectory()) {
                    queue.add(new DirEntry(child, current.depth + 1));
                } else if (child.isFile()) {
                    stats.totalBytes += child.length();
                    String lower = child.getName().toLowerCase(Locale.US);
                    if (lower.endsWith(".pak")) {
                        stats.pakCount++;
                        if (pakFiles.size() < MAX_FILES_RECORDED) {
                            pakFiles.add(relativePath(basePath, child));
                        }
                    } else if (lower.endsWith(".utoc")) {
                        stats.utocCount++;
                        if (utocFiles.size() < MAX_FILES_RECORDED) {
                            utocFiles.add(relativePath(basePath, child));
                        }
                    } else if (lower.endsWith(".ucas")) {
                        stats.ucasCount++;
                    }
                }
            }
        }
        return stats;
    }

    private static String relativePath(@NonNull String basePath, @NonNull File file) {
        String full = file.getAbsolutePath();
        if (full.startsWith(basePath)) {
            String rel = full.substring(basePath.length());
            if (rel.startsWith(File.separator)) {
                return rel.substring(1);
            }
            return rel;
        }
        return file.getName();
    }

    private static boolean hasMagic(@NonNull File file, long offset, @NonNull byte[] magic) {
        try (FileInputStream fis = new FileInputStream(file)) {
            long skipped = 0;
            while (skipped < offset) {
                long n = fis.skip(offset - skipped);
                if (n <= 0) {
                    return false;
                }
                skipped += n;
            }
            byte[] buf = new byte[magic.length];
            int read = readFully(fis, buf);
            return read == magic.length && Arrays.equals(buf, magic);
        } catch (IOException e) {
            return false;
        }
    }

    private static int readFully(@NonNull FileInputStream fis, @NonNull byte[] dst) throws IOException {
        int total = 0;
        while (total < dst.length) {
            int n = fis.read(dst, total, dst.length - total);
            if (n < 0) {
                break;
            }
            total += n;
        }
        return total;
    }

    @Nullable
    private static File findChildDirectory(@NonNull File parent, @NonNull String name) {
        File exact = new File(parent, name);
        if (exact.isDirectory()) {
            return exact;
        }
        File[] children = parent.listFiles();
        if (children == null) {
            return null;
        }
        for (File child : children) {
            if (child.isDirectory() && child.getName().equalsIgnoreCase(name)) {
                return child;
            }
        }
        return null;
    }

    @Nullable
    private static File findChildFile(@NonNull File parent, @NonNull String name) {
        File exact = new File(parent, name);
        if (exact.isFile()) {
            return exact;
        }
        File[] children = parent.listFiles();
        if (children == null) {
            return null;
        }
        for (File child : children) {
            if (child.isFile() && child.getName().equalsIgnoreCase(name)) {
                return child;
            }
        }
        return null;
    }

    private static ScanResult fail(
            @NonNull Status status,
            @NonNull String message,
            @Nullable File rootDir,
            @Nullable File exefsDir,
            @Nullable File romfsDir,
            @Nullable File mainFile,
            @Nullable File npdmFile,
            @Nullable String detectedTitleIdHex,
            long mainSizeBytes,
            @NonNull List<String> warnings
    ) {
        Log.w(TAG, "[" + status.name() + "] " + message);
        return new ScanResult(
                false,
                status,
                message,
                rootDir,
                exefsDir,
                romfsDir,
                mainFile,
                npdmFile,
                detectedTitleIdHex,
                mainSizeBytes,
                0L,
                0,
                0,
                0,
                Collections.emptyList(),
                Collections.emptyList(),
                warnings
        );
    }
}
