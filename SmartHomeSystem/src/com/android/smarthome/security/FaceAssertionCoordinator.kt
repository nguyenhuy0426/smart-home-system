package com.android.smarthome.security

import android.content.Context
import com.android.smarthome.mesh.BleMeshService
import com.android.smarthome.mesh.MeshMessages
import com.android.smarthome.mesh.MeshVendorCodec
import org.json.JSONObject
import java.security.SecureRandom
import java.util.concurrent.atomic.AtomicLong

/** Joins terminal face evidence to a fresh node challenge and a Keystore signature. */
class FaceAssertionCoordinator(context: Context, private val status: (String) -> Unit) : AutoCloseable {
    private val appContext=context.applicationContext
    private val signer=FaceAssertionSigner()
    private val exchange=FaceAssertionExchange()
    private val bootId=SecureRandom().nextInt().toLong().and(0xffff_ffffL).let{if(it==0L)1L else it}
    private val sequence=AtomicLong(1)
    private val modelHash:ByteArray
    private var mesh:BleMeshService?=null
    private val vendorListener:(Int,Int,Any)->Unit={source,opcode,value->onVendor(source,opcode,value)}

    init {
        val manifest=JSONObject(appContext.assets.open("face/MODEL_MANIFEST.json").bufferedReader().use{it.readText()})
        modelHash=decodeHex(manifest.getString("model_set_hash_sha256"),FaceAssertionCodec.MODEL_HASH_SIZE)
    }

    @Synchronized fun attach(service:BleMeshService?){
        mesh?.removeVendorListener(vendorListener);mesh=service;service?.addVendorListener(vendorListener)
    }

    @Synchronized fun submitVerifiedEvidence(nodeAddress:Int,authorizing:Boolean):Boolean{
        if(!authorizing){status("Face verified, but unlock remains disabled pending PAD calibration");return false}
        val service=mesh?:run{status("BLE Mesh is not connected");return false}
        val now=System.currentTimeMillis()/1000L
        val next=sequence.getAndUpdate{if(it>=0xffff_ffffL)1L else it+1L}
        return try{
            val request=exchange.begin(nodeAddress,bootId,next,now)
            service.sendVendor(nodeAddress,MeshVendorCodec.OP_FACE_CHALLENGE_REQUEST,
                MeshVendorCodec.encodeChallengeRequest(request)).also{if(!it)status("Mesh challenge request was not queued")}
        }catch(error:RuntimeException){status("Face assertion exchange rejected: ${error.message}");false}
    }

    @Synchronized private fun onVendor(source:Int,opcode:Int,value:Any){
        try{
            when{
                opcode==MeshVendorCodec.OP_FACE_CHALLENGE_RESPONSE&&value is FaceAssertionCodec.Challenge->{
                    val claims=exchange.acceptChallenge(source,value,System.currentTimeMillis()/1000L,signer.keyId(),modelHash)
                    val wire=MeshVendorCodec.encodeFaceAssertion(claims,signer.signClaims(claims))
                    if(mesh?.sendVendor(source,MeshVendorCodec.OP_FACE_ASSERTION,wire)!=true)status("Signed Face Assertion was not queued")
                    else status("Signed Face Assertion sent")
                }
                opcode==MeshVendorCodec.OP_FACE_ASSERTION_RESULT&&value is MeshMessages.AssertionResult->{
                    val result=exchange.acceptResult(source,value,System.currentTimeMillis()/1000L)
                    status(if(result==FaceAssertionExchange.Result.GRANTED)"Door unlock accepted by relay owner" else "Face Assertion denied by relay owner")
                }
            }
        }catch(error:Exception){status("Rejected Face Assertion response: ${error.message}")}
    }

    override fun close(){attach(null)}
    private fun decodeHex(value:String,size:Int):ByteArray{
        require(value.length==size*2&&value.all{it.isDigit()||it.lowercaseChar() in 'a'..'f'}){"invalid model hash"}
        return ByteArray(size){value.substring(it*2,it*2+2).toInt(16).toByte()}
    }
}
