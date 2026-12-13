package dev.xrconsole;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.List;

/** Reads and updates key=value lines in xrconsole.conf, keeping the user's other lines and comments. */
final class ConfigFile {
    private final File file;

    ConfigFile(File dir) {
        this.file = new File(dir, "xrconsole.conf");
    }

    String get(String key) {
        for (String line : readLines()) {
            String body = stripComment(line);
            int eq = body.indexOf('=');
            if (eq > 0 && body.substring(0, eq).trim().equals(key)) {
                String value = body.substring(eq + 1).trim();
                return value.isEmpty() ? null : value;
            }
        }
        return null;
    }

    void set(String key, String value) throws IOException {
        // Rewriting the file from what could be read: if it exists but can't be read, writing would
        // drop every other line, so give up instead.
        List<String> lines;
        try {
            lines = file.exists() ? new ArrayList<>(Files.readAllLines(file.toPath(), StandardCharsets.UTF_8))
                    : new ArrayList<>();
        } catch (IOException e) {
            throw new IOException("读不出现有的 " + file.getName() + "，为了不覆盖它，这次没有保存（" + e + "）", e);
        }
        boolean replaced = false;
        for (int i = 0; i < lines.size(); i++) {
            String body = stripComment(lines.get(i));
            int eq = body.indexOf('=');
            if (eq > 0 && body.substring(0, eq).trim().equals(key)) {
                lines.set(i, key + "=" + value);
                replaced = true;
                break;
            }
        }
        if (!replaced) lines.add(key + "=" + value);
        file.getParentFile().mkdirs();
        // Write a new file and rename it over the old one: that needs write access to the app's
        // files dir only, not to the old file, which may have been pushed with adb (owned by
        // another user, so not writable in place); a failed write also leaves the old file intact.
        Path tmp = new File(file.getParentFile(), file.getName() + ".tmp").toPath();
        try {
            Files.write(tmp, lines, StandardCharsets.UTF_8);
            Files.move(tmp, file.toPath(), StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        } finally {
            Files.deleteIfExists(tmp);
        }
    }

    private List<String> readLines() {
        try {
            return new ArrayList<>(Files.readAllLines(file.toPath(), StandardCharsets.UTF_8));
        } catch (IOException e) {
            return new ArrayList<>();
        }
    }

    private static String stripComment(String line) {
        int hash = line.indexOf('#');
        return hash >= 0 ? line.substring(0, hash) : line;
    }
}
