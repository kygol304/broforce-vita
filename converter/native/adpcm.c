/* IMA ADPCM in blocks of 36 bytes and 64 samples per channel, like the ADPCM sounds the game already has. */
#include <stdint.h>
static const int S[89]={7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
static const int I[8]={-1,-1,-1,-1,2,4,6,8};
/* tete=1: the sample in the header is the first one played; tete=0: it comes before the first one */
void encode(const int16_t *x, int n, int c, uint8_t *o, int tete){
  for(int v=0;v<c;v++){ int ix=0,p=0;
    for(int b=0;b*64<n;b++){
      uint8_t *d=o+b*36*c;
      #define X(k) ((b*64+(k))<n?x[(b*64+(k))*c+v]:(n?x[(n-1)*c+v]:0))
      if(tete||b==0) p=X(0);
      if(b==0){ int m=0; for(int k=1;k<64;k++){int e=X(k)-X(k-1); if(e<0)e=-e; m+=e;} m=m/63; while(ix<88&&S[ix]<m)ix++; }
      uint8_t *h=d+4*v; h[0]=p&255; h[1]=(p>>8)&255; h[2]=ix; h[3]=0;
      for(int k=0;k<64;k++){
        int e=X(k+tete)-p, s=S[ix], q=0; if(e<0){q=8;e=-e;}
        int t=s, df=s>>3; if(e>=t){q|=4;e-=t;df+=s;} t>>=1; if(e>=t){q|=2;e-=t;df+=s>>1;} t>>=1; if(e>=t){q|=1;df+=s>>2;}
        p+= q&8?-df:df; if(p>32767)p=32767; if(p<-32768)p=-32768;
        if(!(tete&&k==63)||1){ ix+=I[q&7]; if(ix<0)ix=0; if(ix>88)ix=88; }
        uint8_t *y=d+4*c+(k/8)*4*c+4*v+(k%8)/2; if(k&1)*y|=q<<4; else *y=q;
      } } } }
