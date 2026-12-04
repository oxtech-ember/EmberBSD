/* Private VM configuration only. */
#ifndef MIV_FRONT_FIXTURE_H
#define MIV_FRONT_FIXTURE_H
struct cixvpu_m2m_frontend;
int miv_front_attach(device_t, struct cixvpu_m2m_frontend **);
int miv_front_detach(struct cixvpu_m2m_frontend *);
#endif
