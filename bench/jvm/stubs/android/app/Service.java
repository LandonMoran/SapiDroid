package android.app;
import android.content.Intent;
import android.os.IBinder;
public class Service {
    public void onCreate(){}
    public void onDestroy(){}
    public void onStop(){}
    public IBinder onBind(Intent intent){ return null; }
}
