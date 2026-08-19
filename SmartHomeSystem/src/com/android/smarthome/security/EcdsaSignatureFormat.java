package com.android.smarthome.security;

import java.io.ByteArrayOutputStream;
import java.math.BigInteger;
import java.security.SignatureException;
import java.util.Arrays;

/** Strict P-256 DER/raw conversion and canonical low-S enforcement. */
public final class EcdsaSignatureFormat {
    public static final BigInteger CURVE_ORDER = new BigInteger(
            "FFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551",16);
    private static final BigInteger HALF_ORDER = CURVE_ORDER.shiftRight(1);
    private EcdsaSignatureFormat() {}

    public static byte[] derToRawLowS(byte[] der) throws SignatureException {
        if (der == null || der.length < 8 || der.length > 72 || der[0] != 0x30
                || (der[1] & 0xff) != der.length - 2) throw new SignatureException("DER sequence");
        int[] offset={2}; BigInteger r=readInteger(der,offset); BigInteger s=readInteger(der,offset);
        if(offset[0]!=der.length)throw new SignatureException("DER trailing data");
        if(s.compareTo(HALF_ORDER)>0)s=CURVE_ORDER.subtract(s);
        byte[] raw=new byte[64];writeScalar(r,raw,0);writeScalar(s,raw,32);return raw;
    }

    public static byte[] rawToDer(byte[] raw) throws SignatureException {
        requireScalars(raw,false);
        byte[] r=integerBytes(Arrays.copyOfRange(raw,0,32));
        byte[] s=integerBytes(Arrays.copyOfRange(raw,32,64));
        ByteArrayOutputStream out=new ByteArrayOutputStream(6+r.length+s.length);
        out.write(0x30);out.write(4+r.length+s.length);out.write(0x02);out.write(r.length);out.writeBytes(r);
        out.write(0x02);out.write(s.length);out.writeBytes(s);return out.toByteArray();
    }

    public static void requireCanonicalLowS(byte[] raw) throws SignatureException {
        BigInteger[] values=requireScalars(raw,true);
        if(values[1].compareTo(HALF_ORDER)>0)throw new SignatureException("high-S");
    }

    private static BigInteger readInteger(byte[] der,int[] offset)throws SignatureException{
        if(offset[0]+2>der.length||der[offset[0]++]!=0x02)throw new SignatureException("DER integer");
        int length=der[offset[0]++]&0xff;if(length<1||offset[0]+length>der.length)throw new SignatureException("DER length");
        byte[] value=Arrays.copyOfRange(der,offset[0],offset[0]+length);offset[0]+=length;
        if((value[0]&0x80)!=0||(length>1&&value[0]==0&&(value[1]&0x80)==0))throw new SignatureException("DER non-minimal/negative");
        BigInteger integer=new BigInteger(1,value);validateScalar(integer);return integer;
    }
    private static BigInteger[] requireScalars(byte[] raw,boolean canonical)throws SignatureException{
        if(raw==null||raw.length!=64)throw new SignatureException("raw length");
        BigInteger r=new BigInteger(1,Arrays.copyOfRange(raw,0,32));BigInteger s=new BigInteger(1,Arrays.copyOfRange(raw,32,64));
        validateScalar(r);validateScalar(s);return new BigInteger[]{r,s};
    }
    private static void validateScalar(BigInteger value)throws SignatureException{
        if(value.signum()<=0||value.compareTo(CURVE_ORDER)>=0)throw new SignatureException("scalar range");
    }
    private static void writeScalar(BigInteger value,byte[] output,int offset)throws SignatureException{
        validateScalar(value);byte[] encoded=value.toByteArray();int source=encoded.length>32?encoded.length-32:0;
        int length=encoded.length-source;if(length>32)throw new SignatureException("scalar size");
        System.arraycopy(encoded,source,output,offset+32-length,length);
    }
    private static byte[] integerBytes(byte[] scalar){int first=0;while(first<31&&scalar[first]==0)first++;int length=32-first;boolean pad=(scalar[first]&0x80)!=0;byte[] out=new byte[length+(pad?1:0)];System.arraycopy(scalar,first,out,pad?1:0,length);return out;}
}
