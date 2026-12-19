// Compares src/exact/b360_format.cpp with the C library: 27 formats on
// 400,000 random values (integers, short binary fractions that hit halfway
// cases, seed-like values, any bit pattern), strtod round trips and special
// strings (hex, inf/nan, subnormals, overflow, junk). Prints the first
// differences and a count.
#define B360_EXACT_IMPL
#include "b360_libc.h"
#include <cstring>
#include <cstdint>
static uint64_t s=0x9E3779B97F4A7C15ULL; static uint64_t xr(){s^=s<<13;s^=s>>7;s^=s<<17;return s;}
static double randd(){
  switch(xr()%8){
    case 0: {uint64_t b=xr(); double d; memcpy(&d,&b,8); return d;}          // any bits
    case 1: return (double)(int64_t)(xr()%2000001) - 1000000;                 // integers
    case 2: return ((double)(xr()%100000))/ (double)(1<<(xr()%20));           // short binary fractions (ties!)
    case 3: return (xr()>>11)*(1.0/9007199254740992.0);                        // [0,1)
    case 4: { double v=(xr()>>11)*(1.0/9007199254740992.0); return v*pow(10.0,(int)(xr()%40)-20); }
    case 5: return ((double)(xr()%2000))/8.0 - 125;                           // x.125 ties
    case 6: { double v=(2.134453429141+((xr()>>11)*(1.0/9007199254740992.0))*1.72431234); return v-floor(v);}
    default: return (double)(xr()%1000)*0.05;
  }
}
int main(){ b360_fpu_init();
  const char* fmts[]={"%.14g","%.13f","%.3f","%f","%g","%e","%.0f","%.1f","%.2f","%.17g","%.0e","%#.0f","%+.4e","%10.3f","%-12.5g","%012.4f","% g","%#g","%.20f","%.1g","%G","%E","%.15g","%5.2f%%","%d|%.3f|%s|%x|%5.1g","%.99f","%.40e"};
  long bad=0,tot=0;
  for(long i=0;i<400000;i++){
    double v=randd();
    for(const char* f: fmts){
      char a[2000],b[2000];
      if(strchr(f,'d')){ snprintf(a,sizeof a,f,(int)i,v,"str",(unsigned)i,v); b360_snprintf(b,sizeof b,f,(int)i,v,"str",(unsigned)i,v);}
      else { snprintf(a,sizeof a,f,v); b360_snprintf(b,sizeof b,f,v); }
      tot++;
      if(strcmp(a,b)){ if(bad<15) printf("%s %.17g: glibc[%s] ours[%s]\n",f,v,a,b); bad++; }
    }
    // strtod round trip via several renderings
    char t[64]; snprintf(t,sizeof t,"%.17g",v); 
    const char* ins[]={t};
    for(const char* in: ins){ char*e1,*e2; double x=strtod(in,&e1), y=b360_strtod(in,&e2); tot++; if(memcmp(&x,&y,8)&&!(x!=x&&y!=y) || e1!=e2){ if(bad<15) printf("strtod %s: %.17g vs %.17g\n",in,x,y); bad++;}}
  }
  const char* strs[]={"0x10","0x1.8p3","  -12.5e3xyz","1e","1e+","inf","-Infinity","nan","nan(123)","-nan",".5","5.","."," +.e1","1e400","1e-400","4.9406564584124654e-324","2.4703282292062327e-324","2.4703282292062328e-324","123456789012345678901234567890","0.1000000000000000055511151231257827021181583404541015625","0x","0xg","-0","1_000","   ","0x1p-1074","0x1.fffffffffffff8p1023","0X1P+2", "9007199254740993", "1.7976931348623158e308","1.7976931348623159e308"};
  for(const char* in: strs){ char*e1,*e2; double x=strtod(in,&e1), y=b360_strtod(in,&e2); tot++;
    if((memcmp(&x,&y,8)&&!(x!=x&&y!=y)) || e1!=e2){ printf("strtod [%s]: glibc %.17g (+%d) ours %.17g (+%d)\n",in,x,(int)(e1-in),y,(int)(e2-in)); bad++;}}
  char sm[8]; int n1=snprintf(sm,5,"%.3f",3.14159), n2=b360_snprintf(sm,5,"%.3f",3.14159); printf("trunc %d %d [%s]\n",n1,n2,sm);
  printf("%ld/%ld differ\n",bad,tot);
}
