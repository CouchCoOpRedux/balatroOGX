/* Writes reference results from the host C library (64-bit glibc) for
   math_check.c: random inputs to pow, exp, log, log10, sin and cos, plus
   powers of ten, blind-size-like powers and log10 of a range of scores. */
#include <math.h>
#include <stdio.h>
#include <stdint.h>
static uint64_t s=88172645463325252ULL; static uint64_t xr(){s^=s<<13;s^=s>>7;s^=s<<17;return s;}
static double rnd(double lo,double hi){return lo+(hi-lo)*(xr()>>11)*(1.0/9007199254740992.0);}
static void w(double a,double b,double r,int f){fwrite(&f,4,1,stdout);fwrite(&a,8,1,stdout);fwrite(&b,8,1,stdout);fwrite(&r,8,1,stdout);}
int main(){
  for(long i=0;i<1000000;i++){double x=rnd(0.001,1e6),y=rnd(-20,20),z=rnd(-700,700),q=rnd(-1e4,1e4);
    w(x,y,pow(x,y),0); w(z,0,exp(z),1); w(x,0,log(x),2); w(x,0,log10(x),3); w(q,0,sin(q),4); w(q,0,cos(q),5);}
  for(int k=-20;k<=300;k++) w(10,k,pow(10,k),0);
  for(double a=0;a<40;a+=0.25) for(double b=0.5;b<4;b+=0.125) w(a,b,pow(a,b),0);
  for(double v=1;v<1e300;v*=1.37) w(v,0,log10(v),3);
}
