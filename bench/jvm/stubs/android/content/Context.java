package android.content;
import java.io.File;
public class Context {
    public static final int MODE_PRIVATE = 0;
    private final File filesDir, cacheDir;
    public Context(File filesDir, File cacheDir){ this.filesDir=filesDir; this.cacheDir=cacheDir; }
    public File getFilesDir(){ return filesDir; }
    public File getCacheDir(){ return cacheDir; }
    public File getExternalFilesDir(String type){ return null; }
}
