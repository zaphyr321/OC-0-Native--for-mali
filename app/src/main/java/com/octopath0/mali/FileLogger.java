package com.octopath0.mali;
import android.content.Context;
import java.io.*;
import java.text.SimpleDateFormat;
import java.util.*;
public final class FileLogger {
    private static File customLogFile;
    private static final StringBuilder mem = new StringBuilder();
    public static void init() {}
    public static void init(Context c) {}
    public static synchronized void setGameDir(File dir) {
        if (dir == null) return;
        mem.setLength(0); customLogFile = new File(dir, "octopath0_log.txt"); try (FileWriter fw = new FileWriter(customLogFile, false)) { fw.write(""); } catch (Exception ignored) {}
        writeLine("=== Log diarahkan ke: " + customLogFile.getAbsolutePath() + " ===");
    }
    public static synchronized String getText() { return mem.toString(); }
    public static synchronized void writeLine(String msg) {
        String ts = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
        String line = "[" + ts + "] " + msg;
        mem.append(line).append("\n");
        if (customLogFile != null) try (PrintWriter pw = new PrintWriter(new FileWriter(customLogFile, true))) { pw.println(line); } catch (Exception ignored) {}
    }
}
