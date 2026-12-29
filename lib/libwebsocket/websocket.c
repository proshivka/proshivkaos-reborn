#include <proshivkaos/websocket.h>

/* Keep this protocol library freestanding: the OS does not require a libc
 * string implementation just to perform the WebSocket handshake. */
static void *ws_memcpy(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
static void *ws_memset(void *dst, int value, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    for (size_t i = 0; i < n; ++i) d[i] = (unsigned char)value;
    return dst;
}
static int ws_memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    for (size_t i = 0; i < n; ++i) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}
static size_t ws_strlen(const char *s) { size_t n = 0; while (s && s[n]) ++n; return n; }
static int ws_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return (unsigned char)*a < (unsigned char)*b ? -1 :
           (unsigned char)*a > (unsigned char)*b ? 1 : 0;
}
static int ws_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
    return 0;
}
static char *ws_strchr(const char *s, int c) {
    do { if (*s == (char)c) return (char *)s; } while (*s++);
    return 0;
}
static char *ws_strstr(const char *haystack, const char *needle) {
    if (!*needle) return (char *)haystack;
    for (; *haystack; ++haystack) {
        size_t i = 0;
        while (needle[i] && haystack[i] == needle[i]) ++i;
        if (!needle[i]) return (char *)haystack;
    }
    return 0;
}
#define memcpy  ws_memcpy
#define memset  ws_memset
#define memcmp  ws_memcmp
#define strlen  ws_strlen
#define strcmp  ws_strcmp
#define strncmp ws_strncmp
#define strchr  ws_strchr
#define strstr  ws_strstr

static const char ws_guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
static const char b64_table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

struct sha1_ctx {
    uint32_t h[5];
    uint64_t bits;
    uint8_t block[64];
    size_t used;
};

static uint32_t rol32(uint32_t x, unsigned n) { return (x << n) | (x >> (32u - n)); }

static void sha1_transform(struct sha1_ctx *c, const uint8_t b[64]) {
    uint32_t w[80];
    for (unsigned i = 0; i < 16; ++i)
        w[i] = ((uint32_t)b[i*4] << 24) | ((uint32_t)b[i*4+1] << 16) |
               ((uint32_t)b[i*4+2] << 8) | b[i*4+3];
    for (unsigned i = 16; i < 80; ++i) w[i] = rol32(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
    uint32_t a=c->h[0], d=c->h[3], e=c->h[4], b0=c->h[1], cc=c->h[2];
    for (unsigned i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) { f=(b0 & cc) | ((~b0) & d); k=0x5A827999u; }
        else if (i < 40) { f=b0 ^ cc ^ d; k=0x6ED9EBA1u; }
        else if (i < 60) { f=(b0 & cc) | (b0 & d) | (cc & d); k=0x8F1BBCDCu; }
        else { f=b0 ^ cc ^ d; k=0xCA62C1D6u; }
        uint32_t temp = rol32(a,5) + f + e + k + w[i];
        e=d; d=cc; cc=rol32(b0,30); b0=a; a=temp;
    }
    c->h[0]+=a; c->h[1]+=b0; c->h[2]+=cc; c->h[3]+=d; c->h[4]+=e;
}

static void sha1_init(struct sha1_ctx *c) {
    c->h[0]=0x67452301u; c->h[1]=0xEFCDAB89u; c->h[2]=0x98BADCFEu;
    c->h[3]=0x10325476u; c->h[4]=0xC3D2E1F0u; c->bits=0; c->used=0;
}

static void sha1_update(struct sha1_ctx *c, const void *data, size_t len) {
    const uint8_t *p=(const uint8_t *)data;
    c->bits += (uint64_t)len * 8u;
    while (len) {
        size_t n=64u-c->used; if (n>len) n=len;
        memcpy(c->block+c->used,p,n); c->used+=n; p+=n; len-=n;
        if (c->used==64u) { sha1_transform(c,c->block); c->used=0; }
    }
}

static void sha1_final(struct sha1_ctx *c, uint8_t out[20]) {
    uint64_t bits=c->bits;
    c->block[c->used++]=0x80;
    if (c->used>56) { while(c->used<64)c->block[c->used++]=0; sha1_transform(c,c->block); c->used=0; }
    while(c->used<56)c->block[c->used++]=0;
    for(unsigned i=0;i<8;i++)c->block[63-i]=(uint8_t)(bits>>(i*8));
    sha1_transform(c,c->block);
    for(unsigned i=0;i<5;i++){out[i*4]=(uint8_t)(c->h[i]>>24);out[i*4+1]=(uint8_t)(c->h[i]>>16);out[i*4+2]=(uint8_t)(c->h[i]>>8);out[i*4+3]=(uint8_t)c->h[i];}
    memset(c,0,sizeof(*c));
}

static size_t base64_encode(const uint8_t *src, size_t len, char *out, size_t cap) {
    size_t need=((len+2)/3)*4;
    if (cap < need + 1) return 0;
    size_t i=0,o=0;
    while(i<len){
        uint32_t v=(uint32_t)src[i++]<<16;
        int have2=i<len; if(have2)v|=(uint32_t)src[i++]<<8;
        int have3=i<len; if(have3)v|=src[i++];
        out[o++]=b64_table[(v>>18)&63]; out[o++]=b64_table[(v>>12)&63];
        out[o++]=have2?b64_table[(v>>6)&63]:'='; out[o++]=have3?b64_table[v&63]:'=';
    }
    out[o]='\0'; return o;
}

static int ascii_lower(int c) { return c >= 'A' && c <= 'Z' ? c + ('a'-'A') : c; }
static int ci_equal_n(const char *a, const char *b, size_t n) {
    for(size_t i=0;i<n;i++) if(ascii_lower((unsigned char)a[i])!=ascii_lower((unsigned char)b[i]))return 0;
    return 1;
}
static int ci_has_token(const char *value, const char *needle) {
    size_t n = strlen(needle);
    const char *p = value;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',') ++p;
        const char *start = p;
        while (*p && *p != ',' && *p != ' ' && *p != '\t') ++p;
        if ((size_t)(p - start) == n && ci_equal_n(start, needle, n)) return 1;
        while (*p && *p != ',') ++p;
    }
    return 0;
}
static char *trim_header(char *s) {
    while(*s==' '||*s=='\t')++s;
    size_t n=strlen(s); while(n&&(s[n-1]==' '||s[n-1]=='\t'||s[n-1]=='\r'))s[--n]='\0';
    return s;
}

static int send_all(pos_ws_t *ws, const void *data, size_t len) {
    const uint8_t *p=(const uint8_t *)data;
    while(len){ int n=ws->io.send(ws->io.ctx,p,len); if(n<=0)return POS_WS_ERR_IO; if((size_t)n>len)return POS_WS_ERR_IO; p+=(size_t)n;len-=(size_t)n; }
    return 0;
}

static int recv_exact(pos_ws_t *ws, void *data, size_t len, long wait) {
    uint8_t *p=(uint8_t *)data;
    while(len){ int n=ws->io.recv(ws->io.ctx,p,len,wait); if(n<=0)return POS_WS_ERR_IO; if((size_t)n>len)return POS_WS_ERR_IO; p+=(size_t)n;len-=(size_t)n; }
    return 0;
}

static int append_text(char *dst, size_t cap, size_t *at, const char *s) {
    size_t n=strlen(s); if(*at+n>=cap)return -1; memcpy(dst+*at,s,n);*at+=n;dst[*at]='\0';return 0;
}

int pos_ws_handshake(pos_ws_t *ws, const pos_ws_io_t *io,
                      const char *host, uint16_t port, const char *path,
                      long wait) {
    if(!ws||!io||!io->send||!io->recv||!io->random||!host||!path||!*host||path[0]!='/')return POS_WS_ERR_ARGUMENT;
    memset(ws,0,sizeof(*ws)); ws->io=*io;
    for(const char *p=host;*p;p++) if(*p=='\r'||*p=='\n'||*p==' '||*p=='\t')return POS_WS_ERR_ARGUMENT;
    for(const char *p=path;*p;p++) if(*p=='\r'||*p=='\n'||*p==' ')return POS_WS_ERR_ARGUMENT;

    uint8_t nonce[16], digest[20]; char key[32], expected[40];
    if(io->random(io->ctx,nonce,sizeof(nonce))!=0)return POS_WS_ERR_RANDOM;
    if(!base64_encode(nonce,sizeof(nonce),key,sizeof(key)))return POS_WS_ERR_MEMORY;
    struct sha1_ctx sha; sha1_init(&sha); sha1_update(&sha,key,strlen(key)); sha1_update(&sha,ws_guid,sizeof(ws_guid)-1); sha1_final(&sha,digest);
    if(!base64_encode(digest,sizeof(digest),expected,sizeof(expected)))return POS_WS_ERR_MEMORY;

    char request[2048]; size_t at=0; request[0]='\0';
    if(append_text(request,sizeof(request),&at,"GET ")<0||append_text(request,sizeof(request),&at,path)<0||
       append_text(request,sizeof(request),&at," HTTP/1.1\r\nHost: ")<0||append_text(request,sizeof(request),&at,host)<0)return POS_WS_ERR_MEMORY;
    char portbuf[8];
    if(port!=80){
        portbuf[0]=':'; unsigned v=port; char digits[5];size_t dn=0;do{digits[dn++]=(char)('0'+v%10);v/=10;}while(v&&dn<sizeof(digits));
        for(size_t i=0;i<dn;i++) portbuf[1+i]=digits[dn-1-i];
        portbuf[dn+1]='\0';
        if(append_text(request,sizeof(request),&at,portbuf)<0)return POS_WS_ERR_MEMORY;
    }
    if(append_text(request,sizeof(request),&at,"\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ")<0||
       append_text(request,sizeof(request),&at,key)<0||
       append_text(request,sizeof(request),&at,"\r\nSec-WebSocket-Version: 13\r\n\r\n")<0)return POS_WS_ERR_MEMORY;
    int rc=send_all(ws,request,at); if(rc<0)return rc;

    char response[POS_WS_HTTP_MAX+1]; size_t used=0; int found=0;
    while(used<POS_WS_HTTP_MAX){
        int n=io->recv(io->ctx,response+used,1,wait);
        if(n<=0)return POS_WS_ERR_IO;
        if(n!=1)return POS_WS_ERR_IO;
        ++used; response[used]='\0';
        if(used>=4&&memcmp(response+used-4,"\r\n\r\n",4)==0){found=1;break;}
    }
    if(!found)return POS_WS_ERR_HTTP;
    char *line_end=strstr(response,"\r\n");
    if(!line_end||!(strncmp(response,"HTTP/1.1 101 ",13)==0||strncmp(response,"HTTP/1.0 101 ",13)==0))return POS_WS_ERR_HTTP;
    int upgrade=0, connection=0, accept=0;
    char *line=line_end+2;
    while(line<response+used-2){
        char *end=strstr(line,"\r\n"); if(!end)break; if(end==line)break; *end='\0';
        char *colon=strchr(line,':');
        if(colon){
            *colon='\0'; char *name=trim_header(line); char *value=trim_header(colon+1);
            if(strlen(name)==7&&ci_equal_n(name,"Upgrade",7)&&ci_has_token(value,"websocket"))upgrade=1;
            else if(strlen(name)==10&&ci_equal_n(name,"Connection",10)&&ci_has_token(value,"upgrade"))connection=1;
            else if(strlen(name)==20&&ci_equal_n(name,"Sec-WebSocket-Accept",20)&&strcmp(value,expected)==0)accept=1;
        }
        line=end+2;
    }
    if(!upgrade||!connection||!accept)return POS_WS_ERR_HTTP;
    ws->connected=1; ws->close_sent=0; ws->close_code=0;
    return POS_WS_OK;
}

static int send_frame(pos_ws_t *ws, uint8_t opcode, const void *data, size_t len) {
    if(!ws||!ws->connected||(!data&&len)||!ws->io.random)return POS_WS_ERR_STATE;
    if((opcode&8u)&&(len>125u))return POS_WS_ERR_ARGUMENT;
    if(len>POS_WS_MAX_FRAME)return POS_WS_ERR_TOO_LARGE;
    uint8_t mask[4]; if(ws->io.random(ws->io.ctx,mask,sizeof(mask))!=0)return POS_WS_ERR_RANDOM;
    uint8_t hdr[14];size_t hn=0;hdr[hn++]=(uint8_t)(0x80u|opcode);
    if(len<126u)hdr[hn++]=(uint8_t)(0x80u|len);
    else if(len<=65535u){hdr[hn++]=0x80u|126u;hdr[hn++]=(uint8_t)(len>>8);hdr[hn++]=(uint8_t)len;}
    else {hdr[hn++]=0x80u|127u;for(int i=7;i>=0;i--)hdr[hn++]=(uint8_t)((uint64_t)len>>(i*8));}
    memcpy(hdr+hn,mask,4);hn+=4;
    int rc=send_all(ws,hdr,hn);if(rc<0)return rc;
    const uint8_t *p=(const uint8_t *)data;uint8_t chunk[512];size_t off=0;
    while(off<len){size_t n=len-off;if(n>sizeof(chunk))n=sizeof(chunk);for(size_t i=0;i<n;i++)chunk[i]=p[off+i]^mask[(off+i)&3u];rc=send_all(ws,chunk,n);if(rc<0)return rc;off+=n;}
    return 0;
}

int pos_ws_send_text(pos_ws_t *ws, const void *text, size_t len) { return send_frame(ws,0x1,text,len); }
int pos_ws_send_binary(pos_ws_t *ws, const void *data, size_t len) { return send_frame(ws,0x2,data,len); }
int pos_ws_send_ping(pos_ws_t *ws, const void *data, size_t len) { return send_frame(ws,0x9,data,len); }

static int read_frame_header(pos_ws_t *ws, uint8_t *fin, uint8_t *opcode,
                             uint8_t *masked, uint8_t mask[4], uint64_t *length,
                             long wait) {
    uint8_t h[2]; if(recv_exact(ws,h,2,wait)<0)return POS_WS_ERR_IO;
    *fin=(h[0]>>7)&1u; *opcode=h[0]&0x0fu; *masked=(h[1]>>7)&1u;
    if(h[0]&0x70u)return POS_WS_ERR_PROTOCOL;
    uint64_t n=h[1]&0x7fu;
    if(n==126){uint8_t b[2];if(recv_exact(ws,b,2,wait)<0)return POS_WS_ERR_IO;n=((uint64_t)b[0]<<8)|b[1];if(n<126)return POS_WS_ERR_PROTOCOL;}
    else if(n==127){uint8_t b[8];if(recv_exact(ws,b,8,wait)<0)return POS_WS_ERR_IO;if(b[0]&0x80u)return POS_WS_ERR_PROTOCOL;n=0;for(unsigned i=0;i<8;i++)n=(n<<8)|b[i];if(n<65536)return POS_WS_ERR_PROTOCOL;}
    if(n>POS_WS_MAX_FRAME)return POS_WS_ERR_TOO_LARGE;
    if(*masked&&recv_exact(ws,mask,4,wait)<0)return POS_WS_ERR_IO;
    *length=n;return 0;
}

static int read_frame_payload(pos_ws_t *ws, uint8_t *out, size_t cap,
                              uint64_t len, const uint8_t mask[4], int masked,
                              uint64_t *output_offset, long wait) {
    uint8_t tmp[512];
    uint64_t mask_offset = 0;
    while (len) {
        size_t n = len > sizeof(tmp) ? sizeof(tmp) : (size_t)len;
        if (recv_exact(ws, tmp, n, wait) < 0) return POS_WS_ERR_IO;
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = tmp[i];
            if (masked) b ^= mask[(mask_offset + i) & 3u];
            if (out) {
                if (*output_offset + i >= cap) return POS_WS_ERR_TOO_LARGE;
                out[*output_offset + i] = b;
            }
        }
        *output_offset += n;
        mask_offset += n;
        len -= n;
    }
    return 0;
}

int pos_ws_receive(pos_ws_t *ws, void *out, size_t out_capacity,
                    size_t *out_len, long wait) {
    if(!ws||!ws->connected||!out||!out_len)return POS_WS_ERR_STATE;
    *out_len=0;uint8_t *dst=(uint8_t *)out;size_t used=0;uint8_t message_opcode=0;int fragmented=0;
    for(;;){
        uint8_t fin,opcode,masked,mask[4]={0};uint64_t len;
        int rc=read_frame_header(ws,&fin,&opcode,&masked,mask,&len,wait);if(rc<0)return rc;
        if(opcode>=8){
            if(!fin||len>125u)return POS_WS_ERR_PROTOCOL;
            uint8_t control[125];uint64_t off=0;rc=read_frame_payload(ws,control,sizeof(control),len,mask,masked,&off,wait);if(rc<0)return rc;
            if(opcode==0x9){rc=send_frame(ws,0xA,control,(size_t)len);if(rc<0)return rc;*out_len=0;return POS_WS_CONTROL;}
            if(opcode==0xA){*out_len=0;return POS_WS_CONTROL;}
            if(opcode==0x8){
                if (len == 1) return POS_WS_ERR_PROTOCOL;
                if(!ws->close_sent){(void)send_frame(ws,0x8,control,(size_t)len);ws->close_sent=1;}
                ws->connected=0;ws->close_code=len>=2?(uint16_t)(((uint16_t)control[0]<<8)|control[1]):1000;
                *out_len=0;return POS_WS_CLOSED;
            }
            return POS_WS_ERR_PROTOCOL;
        }
        if(opcode==0x1||opcode==0x2){if(fragmented)return POS_WS_ERR_PROTOCOL;message_opcode=opcode;fragmented=!fin;}
        else if(opcode==0x0){if(!fragmented)return POS_WS_ERR_PROTOCOL;fragmented=!fin;}
        else return POS_WS_ERR_PROTOCOL;
        uint64_t offset=used;
        if(len>(uint64_t)(out_capacity-used)){
            /* Drain the remainder so the connection remains frame-aligned. */
            uint64_t discard=0;rc=read_frame_payload(ws,0,0,len,mask,masked,&discard,wait);
            if (rc < 0) return rc;
            return POS_WS_ERR_TOO_LARGE;
        }
        rc=read_frame_payload(ws,dst,out_capacity,len,mask,masked,&offset,wait);if(rc<0)return rc;
        used=(size_t)offset;
        if(fin){*out_len=used;return message_opcode==1?POS_WS_TEXT:POS_WS_BINARY;}
    }
}

int pos_ws_send_close(pos_ws_t *ws, uint16_t code) {
    if(!ws||!ws->connected)return POS_WS_ERR_STATE;
    uint8_t payload[2]={(uint8_t)(code>>8),(uint8_t)code};
    int rc=send_frame(ws,0x8,payload,sizeof(payload));if(rc==0){ws->close_sent=1;ws->close_code=code;}
    return rc;
}

void pos_ws_shutdown(pos_ws_t *ws) {
    if(!ws)return;
    if(ws->connected&&!ws->close_sent)(void)pos_ws_send_close(ws,1000);
    ws->connected=0;
    if(ws->io.close)ws->io.close(ws->io.ctx);
}
