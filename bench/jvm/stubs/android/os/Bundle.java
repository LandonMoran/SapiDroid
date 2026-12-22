package android.os;
import java.util.HashMap;
public class Bundle {
    private final HashMap<String,Boolean> b = new HashMap<>();
    public void putBoolean(String k, boolean v){ b.put(k,v); }
    public boolean getBoolean(String k, boolean d){ Boolean v=b.get(k); return v==null?d:v; }
}
