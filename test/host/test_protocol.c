#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "z1_frame.h"
#include "z1_status.h"
#include "gcode_scan.h"
static int got; static uint8_t lt; static char lp[64];
static void cb(void*c,uint8_t t,const uint8_t*p,size_t n){(void)c;got++;lt=t;memcpy(lp,p,n);lp[n]=0;}
int main(void){
  uint8_t f[64]; size_t n=z1f_build(0xA1,(const uint8_t*)"?",1,f,sizeof f);
  // known-good from the Makera wire: 86 68 00 04 a1 3f crc 55 aa
  printf("frame: "); for(size_t i=0;i<n;i++)printf("%02x ",f[i]); printf("\n");
  z1f_parser_t p; z1f_parser_init(&p,true,cb,NULL);
  uint8_t junk[]={1,2,0x86,3};
  z1f_parser_feed(&p,junk,4);
  for(size_t i=0;i<n;i++) z1f_parser_feed(&p,f+i,1);   // byte by byte
  assert(got==1 && lt==0xA1 && z1f_parser_idle(&p));
  uint8_t two[128]; size_t a=z1f_build(0x81,(const uint8_t*)"<Idle>",6,two,128); size_t b=z1f_build(0xA2,(const uint8_t*)"play /sd/gcodes/a.nc",20,two+a,128-a);
  z1f_parser_feed(&p,two,a+b); assert(got==3 && lt==0xA2 && !strcmp(lp,"play /sd/gcodes/a.nc"));
  two[5]^=1; z1f_parser_feed(&p,two,a); assert(got==3 && p.bad==1);
  z1_status_t s; const char*r="<Tool|MPos:1.0,2.0,-3.5,0,0|WPos:10.000,20.000,5.250,0,0|F:0,100|S:0,100|T:1,-1.474,3|P:15433,37,6120|H:11>";
  assert(z1_status_parse(r,strlen(r),&s)); assert(s.state==Z1_ST_TOOL&&s.tool==1&&s.target_tool==3&&s.line==15433&&s.percent==37&&s.halt==11&&s.wpos[2]==5.25f);
  const char*lr="<Run|MPos:1,2,3,0,0|WPos:1,2,3,0,0|F:3000.0,3000.0,100.0|S:0.0,0.0,100.0,0,18.6,19.5,0,0,0,0|T:8888,0.000,-1|L:1, 1, 0, 20.0,100.0|P:2249,6,462|C:4,1,0,1>";
  assert(z1_status_parse(lr,strlen(lr),&s)); assert(s.tool==Z1_TOOL_LASER&&s.has_laser&&s.laser_mode&&s.laser_on&&s.laser_power==20.0f&&s.laser_scale==100.0f&&s.spindle==0);
  const char*nl="<Idle|MPos:0,0,0|T:1,0,-1|L:0, 0, 0, 0.0,100.0>";
  assert(z1_status_parse(nl,strlen(nl),&s)); assert(s.has_laser&&!s.laser_mode&&!s.laser_on);
  gscan_begin("/sd/gcodes/a.nc\n"); const char*g="G0 X0\nT1 M6\nG1 X1\n(T9 comment)\nT2\nM6\nG1\nM6 T3\n";
  gscan_data(1,(const uint8_t*)g,10); gscan_data(1,(const uint8_t*)g,10); gscan_data(2,(const uint8_t*)g+10,strlen(g)-10); gscan_end(true);
  gscan_file_t gf; assert(gscan_find("gcodes/a.nc",&gf)); printf("changes=%d: T%d@%u T%d@%u T%d@%u\n",gf.n_changes,gf.changes[0].tool,gf.changes[0].line,gf.changes[1].tool,gf.changes[1].line,gf.changes[2].tool,gf.changes[2].line);
  uint32_t at; assert(gscan_next_tool(&gf,3,&at)==2 && at==6);
  printf("all ok\n"); return 0; }
