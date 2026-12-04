/* SPDX-License-Identifier: BSD-2-Clause */
/* Exercise the production boundary with the native video ABI. The separate
 * firmware/prepare contract tests the ring pump using the real implementation. */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <dev/ic/cixvpu_m2m_frontend.h>
#include <dev/ic/cixvpu_hevc_headers.h>
#include "cixvpu_command.h"
#include "cixvpu_fw_plan.h"
typedef void *bus_dma_tag_t;
struct cixvpu_prepared { unsigned dummy; };
struct cixvpu_dma;
struct cixvpu_queue_identity {uint64_t frame_handle,output_handle,input_tag;};
struct cixvpu_queue_event {unsigned kind;struct cixvpu_command_response response;};
#include "pump.h"
#include "frames.h"
static unsigned checks;
#define CHECK(c) do { if (!(c)) {fprintf(stderr,"failure %d: %s\n",__LINE__,#c);exit(1);} checks++; } while (0)
struct cixvpu_m2m_file {
    struct cixvpu_m2m_job current;
    unsigned reads, inputs, captures;
    uint32_t flags, bytes;
};
static struct cixvpu_stream_settings settings;
static struct cixvpu_pump_result result;
static int pump_errno;
static bool forced;
static uint64_t sent_tag;
static unsigned first;
static uint8_t destination[256], raw[384];
int cixvpu_frame_pump_open(struct cixvpu_frame_pump *s,struct cixvpu_prepared *p,
    const struct cixvpu_queue_identity *id,int (*notify)(void *),void *cookie)
{CHECK(s->owner==NULL&&id->input_tag==3&&notify!=NULL&&cookie!=NULL);s->owner=p;return 0;}
int cixvpu_frame_pump_configure(struct cixvpu_frame_pump *s,const struct cixvpu_stream_settings *w)
{CHECK(s->owner!=NULL);settings=*w;return 0;}
int cixvpu_frame_pump_first(struct cixvpu_frame_pump *s,void *coded,size_t n)
{CHECK(s->owner!=NULL&&coded==destination&&n==sizeof(destination));s->started=true;first++;return 0;}
int cixvpu_frame_pump_next(struct cixvpu_frame_pump *s,const void *pixels,size_t n,uint64_t tag,
    bool idr,void *coded,size_t cap)
{CHECK(s->started&&pixels==raw&&n==sizeof(raw)&&raw[0]==0x71&&coded==destination&&cap==sizeof(destination));forced=idr;sent_tag=tag;return 0;}
int cixvpu_frame_pump_step(struct cixvpu_frame_pump *s,struct cixvpu_pump_result *r)
{CHECK(s->owner!=NULL);*r=result;return pump_errno;}
int cixvpu_m2m_front_read(struct cixvpu_m2m_file *f,const struct cixvpu_ticket *t,void *buf,size_t n)
{CHECK(t->owner==f->current.output.owner&&t->sequence==f->current.output.sequence&&n==sizeof(raw));memset(buf,0x71,n);f->reads++;return 0;}
int cixvpu_m2m_front_output(struct cixvpu_m2m_file *f,const struct cixvpu_ticket *t,bool failed)
{CHECK(t->owner==f->current.output.owner&&t->sequence==f->current.output.sequence&&!failed);f->inputs++;return 0;}
int cixvpu_m2m_front_capture(struct cixvpu_m2m_file *f,const struct cixvpu_ticket *t,const void *p,uint32_t n,uint32_t flags)
{CHECK(t->owner==f->current.capture.owner&&t->sequence==f->current.capture.sequence&&p==destination);f->flags=flags;f->bytes=n;f->captures++;return 0;}
#include "frames.c"
static int ring(void *v) { return v ? 0 : EIO; }

/* First 87 bytes emitted by CIX P1 for 2048x1500 Main in the simultaneous
 * FFmpeg/GStreamer run. The next IDR on both clients arrived without them. */
static const uint8_t parameters[] = {
    0x00,0x00,0x00,0x01,0x40,0x01,0x0c,0x01,0xff,0xff,0x01,0x60,0x00,0x00,0x03,0x00,
    0x90,0x00,0x00,0x03,0x00,0x00,0x03,0x00,0x96,0x2c,0x0c,0x00,0x02,0x00,0x00,0x03,
    0x00,0x12,0x00,0x02,0x00,0x02,0x00,0x02,0x80,0x00,0x00,0x00,0x01,0x42,0x01,0x01,
    0x01,0x60,0x00,0x00,0x03,0x00,0x90,0x00,0x00,0x03,0x00,0x00,0x03,0x00,0x96,0xa0,
    0x01,0x00,0x20,0x05,0xe1,0xf7,0x94,0xb9,0x24,0x52,0x4b,0xb2,0x00,0x00,0x00,0x01,
    0x44,0x01,0xc0,0xf2,0xf0,0x33,0x24
};
static const uint8_t idr[] = {0,0,0,1,0x26,0x01,0xaf,0xe0,0xfa};
static size_t first_idr(uint8_t *dst) {
    memcpy(dst,parameters,sizeof(parameters));
    memcpy(dst+sizeof(parameters),idr,sizeof(idr));
    return sizeof(parameters)+sizeof(idr);
}
static void header_tests(void) {
    struct cixvpu_hevc_headers cache={0}, other={0};
    uint8_t au[256], want[256];
    size_t n=first_idr(au), full=first_idr(want);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          n==full && !memcmp(au,want,full));
    n=sizeof(idr); memcpy(au,idr,n);
    CHECK(cixvpu_hevc_repeat_headers(&other,au,sizeof(au),&n)==EPROTO);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,full-1,&n)==ENOSPC &&
          n==sizeof(idr) && !memcmp(au,idr,n));
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,full,&n)==0 &&
          n==full && !memcmp(au,want,full));

    /* The AUD precedes every parameter set and prefix SEI follows them. */
    const uint8_t aud[]={0,0,1,0x46,1,0x10}, sei[]={0,0,1,0x4e,1,0x80};
    const size_t vps=41, sps=35, pps=11;
    memcpy(au,aud,sizeof(aud));
    memcpy(au+sizeof(aud),parameters+vps,sps);
    memcpy(au+sizeof(aud)+sps,sei,sizeof(sei));
    memcpy(au+sizeof(aud)+sps+sizeof(sei),idr,sizeof(idr));
    n=sizeof(aud)+sps+sizeof(sei)+sizeof(idr);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          n==full+sizeof(aud)+sizeof(sei) && !memcmp(au,aud,sizeof(aud)));
    CHECK(!memcmp(au+sizeof(aud),parameters,sizeof(parameters)) &&
          !memcmp(au+sizeof(aud)+sizeof(parameters),sei,sizeof(sei)) &&
          !memcmp(au+n-sizeof(idr),idr,sizeof(idr)));

    /* A new PPS ID may coexist with PPS 0. Replace it with a longer NAL
     * and reuse each ID; P pictures carry their original bytes. */
    const uint8_t pps1[]={0,0,1,0x44,1,0x58,0x8a};
    const uint8_t p[]={0,0,1,0x02,1,0xd0}, idr1[]={0,0,1,0x26,1,0x94};
    memcpy(au,pps1,sizeof(pps1));memcpy(au+sizeof(pps1),p,sizeof(p));
    n=sizeof(pps1)+sizeof(p);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          n==sizeof(pps1)+sizeof(p) && !memcmp(au,pps1,sizeof(pps1)));
    memcpy(au,pps1,sizeof(pps1));au[sizeof(pps1)]=0x38;
    memcpy(au+sizeof(pps1)+1,idr1,sizeof(idr1));n=sizeof(pps1)+1+sizeof(idr1);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          n==vps+sps+sizeof(pps1)+1+sizeof(idr1));
    CHECK(!memcmp(au,parameters,vps+sps) && !memcmp(au+vps+sps,pps1,sizeof(pps1)) &&
          au[vps+sps+sizeof(pps1)]==0x38 && !memcmp(au+n-sizeof(idr1),idr1,sizeof(idr1)));
    memcpy(au,idr1,sizeof(idr1));n=sizeof(idr1);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          !memcmp(au+vps+sps,pps1,sizeof(pps1)) && au[vps+sps+sizeof(pps1)]==0x38);
    memcpy(au,idr,sizeof(idr));n=sizeof(idr);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          !memcmp(au,want,full) && n==full);
    const uint8_t bad_layer[] = {0,0,1,0x26,0x09,0xaf};
    memcpy(au,bad_layer,sizeof(bad_layer));n=sizeof(bad_layer);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==EOPNOTSUPP);
    const uint8_t bad_pps[] = {0,0,1,0x44,1,0x00,0x00,0x03,0x04};
    memcpy(au,bad_pps,sizeof(bad_pps));n=sizeof(bad_pps);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==EPROTO);
    static uint8_t oversized[4200] = {0,0,1,0x40,1,0x0c};
    n=sizeof(oversized);
    CHECK(cixvpu_hevc_repeat_headers(&cache,oversized,sizeof(oversized),&n)==E2BIG);
    /* Changing the length of an early set moves the subsequent cached IDs. */
    memcpy(au,parameters,vps);au[vps]=0x80;memcpy(au+vps+1,idr,sizeof(idr));n=vps+1+sizeof(idr);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          n==full+1 && !memcmp(au+vps+1,parameters+vps,sps+pps));
    memcpy(au,idr1,sizeof(idr1));n=sizeof(idr1);
    CHECK(cixvpu_hevc_repeat_headers(&cache,au,sizeof(au),&n)==0 &&
          !memcmp(au+vps+sps+1,pps1,sizeof(pps1)));
}
int main(void)
{
    struct cixvpu_m2m_frames s={0};
    struct cixvpu_m2m_file f={0};
    struct cixvpu_prepared p={0};
    struct cixvpu_queue_identity id={1,2,3};
    struct cixvpu_m2m_submission r={.layout={16,16,16,256},
        .job={.output={5,11,0},.capture={7,12,0}},.input_size=sizeof(raw),.capture_size=sizeof(destination),
        .fps_q16=9U<<16,.bitrate=4000000,.gop_size=9,.hevc_level=V4L2_MPEG_VIDEO_HEVC_LEVEL_5};
    struct cixvpu_pump_result ev;
    header_tests();
    f.current=r.job;
    r.input_size--;
    CHECK(cixvpu_m2m_frames_begin(&s,&f,&r,&p,&id,ring,&p,destination,sizeof(destination))==EINVAL);
    r.input_size++;
    CHECK(cixvpu_m2m_frames_begin(&s,&f,&r,&p,&id,ring,&p,destination,sizeof(destination))==0);
    CHECK(settings.gop==9&&settings.bitrate==4000000&&settings.fps_q16==(9U<<16)&&
        settings.level==CIXVPU_COMMAND_HEVC_LEVEL_5);
    result.kind=CIX_PUMP_CONFIGURED;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0&&first==1);
    result.kind=CIX_PUMP_INPUT_RETURN;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0&&f.inputs==1&&f.captures==0);
    result.kind=CIX_PUMP_COMPLETE;result.bytes=first_idr(destination);result.keyframe=true;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0&&f.captures==1&&f.bytes==sizeof(parameters)+sizeof(idr)&&
        f.flags==V4L2_BUF_FLAG_KEYFRAME);
    r.job.output.sequence++;r.job.capture.sequence++;r.force_idr=true;f.current=r.job;
    unsigned reads=f.reads;
    r.gop_size++;
    CHECK(cixvpu_m2m_frames_next(&s,&r,raw,sizeof(raw),4,destination,sizeof(destination))==EOPNOTSUPP&&f.reads==reads);
    r.gop_size--;
    CHECK(cixvpu_m2m_frames_next(&s,&r,raw,sizeof(raw),4,destination,sizeof(destination))==0&&forced&&sent_tag==4);
    result.kind=CIX_PUMP_INPUT_RETURN;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0 && f.inputs==2);
    memcpy(destination,idr,sizeof(idr));
    result.kind=CIX_PUMP_COMPLETE;result.bytes=sizeof(idr);
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0 && f.captures==2 &&
          f.bytes==sizeof(parameters)+sizeof(idr) && !memcmp(destination,parameters,sizeof(parameters)) &&
          !memcmp(destination+sizeof(parameters),idr,sizeof(idr)));
    r.job.output.sequence++;r.job.capture.sequence++;f.current=r.job;
    CHECK(cixvpu_m2m_frames_next(&s,&r,raw,sizeof(raw),5,destination,sizeof(destination))==0);
    pump_errno=EIO;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==EIO&&f.inputs==2&&f.captures==2);
    pump_errno=0;result.kind=CIX_PUMP_COMPLETE;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==EIO&&f.inputs==2&&f.captures==2);
    printf("CIX firmware-to-M2M frames: %u checks, 0 failures\n",checks);
    return 0;
}
