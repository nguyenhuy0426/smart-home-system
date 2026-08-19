package com.android.smarthome.security

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.KeyPairGenerator
import java.security.KeyStore
import java.security.MessageDigest
import java.security.Signature
import java.security.interfaces.ECPublicKey
import java.security.spec.ECGenParameterSpec

class FaceAssertionSigner {
    companion object { const val ALIAS="smarthome_face_assertion_p256_v1" }
    private val pair by lazy { loadOrCreate() }

    fun keyId():ByteArray=MessageDigest.getInstance("SHA-256").digest(publicPoint()).copyOfRange(0,8)
    fun publicPoint():ByteArray {
        val key=pair.public as ECPublicKey;return byteArrayOf(0x04)+fixed(key.w.affineX.toByteArray())+fixed(key.w.affineY.toByteArray())
    }
    fun signClaims(claims:FaceAssertionCodec.Claims):ByteArray {
        val signer=Signature.getInstance("SHA256withECDSA");signer.initSign(pair.private);signer.update(FaceAssertionCodec.encodeClaims(claims))
        return EcdsaSignatureFormat.derToRawLowS(signer.sign()).also(EcdsaSignatureFormat::requireCanonicalLowS)
    }
    private fun loadOrCreate():java.security.KeyPair {
        val store=KeyStore.getInstance("AndroidKeyStore").apply{load(null)}
        val privateKey=store.getKey(ALIAS,null)
        val certificate=store.getCertificate(ALIAS)
        if(privateKey!=null&&certificate!=null)return java.security.KeyPair(certificate.publicKey,privateKey as java.security.PrivateKey)
        return KeyPairGenerator.getInstance(KeyProperties.KEY_ALGORITHM_EC,"AndroidKeyStore").run{
            initialize(KeyGenParameterSpec.Builder(ALIAS,KeyProperties.PURPOSE_SIGN)
                .setAlgorithmParameterSpec(ECGenParameterSpec("secp256r1"))
                .setDigests(KeyProperties.DIGEST_SHA256).build());generateKeyPair()
        }
    }
    private fun fixed(value:ByteArray):ByteArray{val output=ByteArray(32);val source=if(value.size>32)value.size-32 else 0;System.arraycopy(value,source,output,32-(value.size-source),value.size-source);return output}
}
