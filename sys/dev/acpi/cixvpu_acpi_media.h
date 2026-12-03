/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DEV_ACPI_CIXVPU_ACPI_MEDIA_H_
#define _DEV_ACPI_CIXVPU_ACPI_MEDIA_H_
#include <sys/types.h>
#include <sys/device.h>
struct acpi_attach_args;
struct cixvpu_resources;
struct cixvpu_media;
/* The caller owns the verified firmware image until successful detach. */
int cixvpu_media_attach(device_t, const struct acpi_attach_args *,
    const struct cixvpu_resources *, const void *, size_t, const uint8_t[32],
    struct cixvpu_media **);
int cixvpu_media_detach(struct cixvpu_media **, int);
#endif
