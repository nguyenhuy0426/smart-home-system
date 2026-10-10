package com.example.smart_home_mobile_app.notifications;

import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.content.Context;
import android.os.Build;

import androidx.core.app.NotificationCompat;

import com.example.smart_home_mobile_app.R;
import com.google.firebase.messaging.FirebaseMessagingService;
import com.google.firebase.messaging.RemoteMessage;

/** Delivers generic lock-screen-safe alerts; detailed event data stays inside the app. */
public final class SmartHomeMessagingService extends FirebaseMessagingService {
    private static final String CHANNEL_ID = "smarthome_alerts";

    @Override
    public void onNewToken(String token) {
        PushTokenRegistrar.persist(getApplicationContext(), token);
    }

    @Override
    public void onMessageReceived(RemoteMessage message) {
        ensureChannel();
        String title = message.getNotification() != null && message.getNotification().getTitle() != null
                ? message.getNotification().getTitle() : getString(R.string.app_name);
        String body = message.getNotification() != null && message.getNotification().getBody() != null
                ? message.getNotification().getBody() : getString(R.string.push_generic_alert);
        NotificationCompat.Builder builder = new NotificationCompat.Builder(this, CHANNEL_ID)
                .setSmallIcon(android.R.drawable.stat_notify_more)
                .setContentTitle(title)
                .setContentText(body)
                .setPriority(NotificationCompat.PRIORITY_HIGH)
                .setAutoCancel(true);
        ((NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE))
                .notify((int) (System.currentTimeMillis() & 0x7fffffff), builder.build());
    }

    private void ensureChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
                    getString(R.string.push_channel_name), NotificationManager.IMPORTANCE_HIGH);
            ((NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE))
                    .createNotificationChannel(channel);
        }
    }
}
