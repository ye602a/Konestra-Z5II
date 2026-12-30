/* libssl 1.1.1 public ABI used by the cross build. Host tests use real headers. */
#ifdef CAMERA_ABI
typedef struct ssl_st SSL;
typedef struct ssl_ctx_st SSL_CTX;
typedef struct ssl_method_st SSL_METHOD;
typedef struct x509_st X509;
typedef struct evp_md_st EVP_MD;
extern const SSL_METHOD *TLS_client_method(void);
extern SSL_CTX *SSL_CTX_new(const SSL_METHOD *);
extern void SSL_CTX_free(SSL_CTX *);
extern SSL *SSL_new(SSL_CTX *);
extern int SSL_set_fd(SSL *,int);
extern int SSL_connect(SSL *);
extern int SSL_read(SSL *,void *,int);
extern int SSL_write(SSL *,const void *,int);
extern int SSL_get_error(const SSL *,int);
extern void SSL_free(SSL *);
extern X509 *SSL_get_peer_certificate(const SSL *);
extern void X509_free(X509 *);
extern int X509_digest(const X509 *,const EVP_MD *,unsigned char *,unsigned int *);
extern const EVP_MD *EVP_sha256(void);
extern long SSL_CTX_ctrl(SSL_CTX *,int,long,void *);
#define SSL_ERROR_WANT_READ 2
#define SSL_ERROR_WANT_WRITE 3
#define SSL_CTX_set_min_proto_version(ctx,v) SSL_CTX_ctrl(ctx,123,v,NULL)
#define TLS1_2_VERSION 0x0303
#else
#include <openssl/ssl.h>
#endif
