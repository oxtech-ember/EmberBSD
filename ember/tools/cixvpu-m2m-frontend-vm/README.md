# Test the CIX video frontend in an EmberBSD VM

Use a private kernel configuration with a test parent on the video bus.
Copy the two video_m2m_front_fixture files in this directory into sys/dev
of that private build. Compile its C file together with the CIX M2M config,
format, memory, stream, transfer, controls, queue and frontend objects. The
parent softc stores a struct cixvpu_m2m_frontend pointer and calls
miv_front_attach(self, &pointer) during attach. After config_detach_children
succeeds, return any error from miv_front_detach(pointer) before releasing
the parent. The test configuration is the sole caller of those functions.

Compile ../cixvpu-m2m-frontend-vm.c for the guest and run it with the
device path assigned to the private endpoint. The program checks its driver
identity before allocating buffers. Scope is CPU echo of sixteen mapped
bytes, independent source timestamps, blocking and nonblocking dequeue,
readiness, the last buffer, rejected cancellation and mapping lifetime.
