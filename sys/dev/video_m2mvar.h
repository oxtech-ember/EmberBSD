/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 EmberBSD contributors. */
#ifndef _DEV_VIDEO_M2MVAR_H_
#define _DEV_VIDEO_M2MVAR_H_

struct video_m2m_hw_if;
struct video_m2m_node;
struct video_m2m_node *video_m2m_node_create(const struct video_m2m_hw_if *, void *);
struct video_m2m_node *video_m2m_node_get(struct video_m2m_node **);
int video_m2m_init(void);
void video_m2m_node_rele(struct video_m2m_node *);
int video_m2m_node_open(struct video_m2m_node *, dev_t, int);
void video_m2m_node_deactivate(struct video_m2m_node **);
void video_m2m_node_detach(struct video_m2m_node **);

#endif
