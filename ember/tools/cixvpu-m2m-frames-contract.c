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
    result.kind=CIX_PUMP_COMPLETE;result.bytes=17;result.keyframe=true;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==0&&f.captures==1&&f.bytes==17&&
        f.flags==V4L2_BUF_FLAG_KEYFRAME);
    r.job.output.sequence++;r.job.capture.sequence++;r.force_idr=true;f.current=r.job;
    unsigned reads=f.reads;
    r.gop_size++;
    CHECK(cixvpu_m2m_frames_next(&s,&r,raw,sizeof(raw),4,destination,sizeof(destination))==EOPNOTSUPP&&f.reads==reads);
    r.gop_size--;
    CHECK(cixvpu_m2m_frames_next(&s,&r,raw,sizeof(raw),4,destination,sizeof(destination))==0&&forced&&sent_tag==4);
    pump_errno=EIO;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==EIO&&f.inputs==1&&f.captures==1);
    pump_errno=0;result.kind=CIX_PUMP_COMPLETE;
    CHECK(cixvpu_m2m_frames_step(&s,&ev)==EIO&&f.inputs==1&&f.captures==1);
    printf("CIX firmware-to-M2M frames: %u checks, 0 failures\n",checks);
    return 0;
}
