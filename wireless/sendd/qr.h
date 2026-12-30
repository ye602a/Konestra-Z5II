/* QR version 2-L, byte mode, one RS block, mask 0. Row-major, 1 = dark.
 * LCD consumers must add a four-module white quiet zone on every edge. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t Matrix[25][25];
static unsigned gf(unsigned a, unsigned b) {
    unsigned v=0;
    while (b) {
        if (b&1) v^=a;
        a=(a<<1)^((a&128)?0x11d:0);
        b>>=1;
    }
    return v;
}
static void qr_box(Matrix m,int x,int y,int r) {
    for(int i=-r;i<=r;i++) for(int j=-r;j<=r;j++) {
        int u=i+x,v=j+y;
        if(u<0||v<0||u>=25||v>=25) continue;
        int a=i<0?-i:i,b=j<0?-j:j,d=a>b?a:b;
        m[v][u]=r==4?(d==3||d<2):(d!=1);
    }
}
static int qr_url(Matrix m,const char *url) {
    size_t n=strlen(url);
    if(n>32) return -1;
    uint8_t c[44]={0},gen[11]={1};
    c[0]=64|(n>>4); c[1]=n<<4;
    for(size_t i=0;i<n;i++) {
        c[i+1]|=(unsigned char)url[i]>>4;
        c[i+2]=url[i]<<4;
    }
    for(size_t i=n+2;i<34;i++) c[i]=(i-n)%2?17:236;
    for(int i=0,p=1;i<10;i++,p=gf(p,2))
        for(int j=i+1;j>0;j--) gen[j]^=gf(gen[j-1],p);
    for(int i=0;i<34;i++) {
        unsigned f=c[i]^c[34];
        memmove(c+34,c+35,9); c[43]=0;
        for(int j=0;j<10;j++) c[j+34]^=gf(f,gen[j+1]);
    }
    memset(m,2,sizeof(Matrix));
    for(int i=0;i<25;i++) m[6][i]=m[i][6]=!(i&1);
    qr_box(m,3,3,4); qr_box(m,21,3,4); qr_box(m,3,21,4); qr_box(m,18,18,2);
    for(int i=0;i<15;i++) {
        int b=(0x77c4>>i)&1;
        if(i<=7) m[i<6?i:i+1][8]=b;
        else m[8][i==8?7:14-i]=b;
        if(i<8) m[8][24-i]=b;
        else m[10+i][8]=b;
    }
    m[17][8]=1;
    int k=0,up=1;
    for(int x=24;x>0;x-=2,up=!up) {
        if(x==6) x--;
        for(int j=0;j<25;j++) for(int u=x;u>=x-1;u--) {
            int y=up?24-j:j;
            if(m[y][u]!=2) continue;
            int bit=k<352?(c[k/8]>>(7-k%8))&1:0;
            m[y][u]=bit^(!((u+y)&1)); k++;
        }
    }
    return k==359?0:-1;
}
static void qr_print(const char *url) {
    Matrix m;
    if(qr_url(m,url)) return;
    for(int y=-4;y<29;y++) {
        for(int x=-4;x<29;x++)
            fputs(y>=0&&x>=0&&y<25&&x<25&&m[y][x]?"##":"  ",stdout);
        puts("");
    }
}
