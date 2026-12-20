package org.betterflash.app;

import android.content.Context;
import android.content.SharedPreferences;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

public final class SecureSecrets {
    private static final String ALIAS = "betterflash.credentials.v1";
    private static final String PREFERENCES = "secure_credentials_v1";
    private SecureSecrets() {}

    private static KeyStore store() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        return store;
    }

    private static SecretKey key(boolean create) throws Exception {
        KeyStore store = store();
        if (store.containsAlias(ALIAS)) return (SecretKey) store.getKey(ALIAS, null);
        if (!create) throw new IllegalStateException("Keystore key unavailable");
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore");
        generator.init(new KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());
        return generator.generateKey();
    }

    public static synchronized String load(Context context, String service) {
        try {
            String encoded = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE).getString(service, null);
            if (encoded == null) return "missing";
            byte[] data = Base64.decode(encoded, Base64.NO_WRAP);
            if (data.length < 29 || data.length > 32768 || data[0] != 1) throw new IllegalStateException("Invalid credential record");
            byte[] iv = java.util.Arrays.copyOfRange(data, 1, 13);
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE, key(false), new GCMParameterSpec(128, iv));
            cipher.updateAAD(service.getBytes(StandardCharsets.UTF_8));
            return "ok:" + new String(cipher.doFinal(data, 13, data.length - 13), StandardCharsets.UTF_8);
        } catch (Exception failure) { return "error:" + failure.getClass().getSimpleName(); }
    }

    public static synchronized String save(Context context, String service, String secret) {
        try {
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.ENCRYPT_MODE, key(true));
            cipher.updateAAD(service.getBytes(StandardCharsets.UTF_8));
            byte[] iv = cipher.getIV();
            if (iv.length != 12) throw new IllegalStateException("Unexpected IV size");
            byte[] ciphertext = cipher.doFinal(secret.getBytes(StandardCharsets.UTF_8));
            byte[] data = new byte[1 + iv.length + ciphertext.length];
            data[0] = 1;
            System.arraycopy(iv, 0, data, 1, iv.length);
            System.arraycopy(ciphertext, 0, data, 13, ciphertext.length);
            SharedPreferences prefs = context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE);
            if (!prefs.edit().putString(service, Base64.encodeToString(data, Base64.NO_WRAP)).commit())
                throw new IllegalStateException("Credential write failed");
            return "ok";
        } catch (Exception failure) { return "error:" + failure.getClass().getSimpleName(); }
    }

    public static synchronized String clear(Context context, String service) {
        try {
            if (!context.getSharedPreferences(PREFERENCES, Context.MODE_PRIVATE).edit().remove(service).commit())
                throw new IllegalStateException("Credential removal failed");
            return "ok";
        } catch (Exception failure) { return "error:" + failure.getClass().getSimpleName(); }
    }
}
