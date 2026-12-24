#include "panel_cert.h"
#include "esp_random.h"
#include "mbedtls/oid.h"
#include "mbedtls/x509_crt.h"
#include <stdio.h>
#include <string.h>

static int random_bytes(void *ctx,unsigned char *out,size_t len)
{
    (void)ctx;
    esp_fill_random(out,len);
    return 0;
}

static bool timestamp(char out[15],const mbedtls_x509_time *t)
{
    return snprintf(out,15,"%04d%02d%02d%02d%02d%02d",
        t->year,t->mon,t->day,t->hour,t->min,t->sec)==14;
}

// Only replace our original IPv4-only leaf. Keep its key, IP and expiration.
bool add_panel_name(access_t *web,const char *name)
{
    mbedtls_x509_crt old;
    mbedtls_pk_context key;
    mbedtls_x509write_cert crt;
    mbedtls_x509_crt_init(&old);
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&crt);
    bool changed=false;
    const mbedtls_x509_sequence *san=&old.subject_alt_names;
    char subject[32],from[15],to[15];
    if (web->cert_len>sizeof web->cert || web->key_len>sizeof web->key ||
        mbedtls_x509_crt_parse_der(&old,web->cert,web->cert_len) ||
        san->next || san->buf.tag!=(MBEDTLS_ASN1_CONTEXT_SPECIFIC|MBEDTLS_X509_SAN_IP_ADDRESS) ||
        san->buf.len!=4 || old.issuer_raw.len!=old.subject_raw.len ||
        memcmp(old.issuer_raw.p,old.subject_raw.p,old.subject_raw.len) ||
        mbedtls_x509_dn_gets(subject,sizeof subject,&old.subject)<0 || strcmp(subject,"CN=AIOCgate") ||
        old.ext_key_usage.next || MBEDTLS_OID_CMP(MBEDTLS_OID_SERVER_AUTH,&old.ext_key_usage.buf) ||
        !timestamp(from,&old.valid_from) || !timestamp(to,&old.valid_to) ||
        mbedtls_pk_parse_key(&key,web->key,web->key_len,NULL,0,random_bytes,NULL) ||
        mbedtls_pk_check_pair(&old.pk,&key,random_bytes,NULL)) goto done;

    mbedtls_x509_san_list ip={.node={.type=MBEDTLS_X509_SAN_IP_ADDRESS,.san.unstructured_name=san->buf}};
    mbedtls_x509_san_list dns={.node={.type=MBEDTLS_X509_SAN_DNS_NAME,
        .san.unstructured_name={.p=(unsigned char *)name,.len=strlen(name)}},.next=&ip};
    unsigned char serial[16],der[sizeof web->cert];
    esp_fill_random(serial,sizeof serial);
    serial[0]=(serial[0]&0x7f)|1;
    mbedtls_x509write_crt_set_md_alg(&crt,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt,&key);
    mbedtls_x509write_crt_set_issuer_key(&crt,&key);
    if (mbedtls_x509write_crt_set_subject_name(&crt,subject) ||
        mbedtls_x509write_crt_set_issuer_name(&crt,subject) ||
        mbedtls_x509write_crt_set_serial_raw(&crt,serial,sizeof serial) ||
        mbedtls_x509write_crt_set_validity(&crt,from,to) ||
        mbedtls_x509write_crt_set_basic_constraints(&crt,0,-1) ||
        mbedtls_x509write_crt_set_key_usage(&crt,MBEDTLS_X509_KU_DIGITAL_SIGNATURE) ||
        mbedtls_x509write_crt_set_ext_key_usage(&crt,&old.ext_key_usage) ||
        mbedtls_x509write_crt_set_subject_alternative_name(&crt,&dns)) goto done;

    int n=mbedtls_x509write_crt_der(&crt,der,sizeof der,random_bytes,NULL);
    if (n>0 && (size_t)n<=sizeof der) {
        memcpy(web->cert,der+sizeof der-n,n);
        web->cert_len=n;
        changed=true;
    }
done:
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&key);
    mbedtls_x509_crt_free(&old);
    return changed;
}
