#!/usr/bin/python3
# Lumia 925 / MSM8960 modem: net/qrtr/smd.c for the old "IPCROUTER" channel, which is an SMD stream
# (see 0001-rpmsg-qcom_smd-stream-channels.patch): bind to that name too and cut the byte stream into
# IPC router v1 packets (32-byte header, payload size in header word 5, padded to 4 bytes).
#   patch-qrtr-smd.py <kernel-src>
import sys
p = sys.argv[1] + "/net/qrtr/smd.c"
s = open(p).read()

def rep(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)

rep(r"""struct qrtr_smd_dev {
	struct qrtr_endpoint ep;
	struct rpmsg_endpoint *channel;
	struct device *dev;
};
""", r"""#define QRTR_SMD_STREAM_BUF	16384
#define QRTR_V1_HDR_LEN		32

struct qrtr_smd_dev {
	struct qrtr_endpoint ep;
	struct rpmsg_endpoint *channel;
	struct device *dev;
	/* stream channel (MSM8960 modem "IPCROUTER"): reassembly buffer */
	bool stream;
	u8 *rxbuf;
	size_t rxlen;
};

/* split an IPC router v1 byte stream into packets */
static int qcom_smd_qrtr_stream_rx(struct qrtr_smd_dev *qdev, const void *data, int len)
{
	if (qdev->rxlen + len > QRTR_SMD_STREAM_BUF) {
		dev_err(qdev->dev, "stream overflow (%zu + %d), resync\n", qdev->rxlen, len);
		qdev->rxlen = 0;
		return 0;
	}
	memcpy(qdev->rxbuf + qdev->rxlen, data, len);
	qdev->rxlen += len;

	while (qdev->rxlen >= QRTR_V1_HDR_LEN) {
		const __le32 *hdr = (const __le32 *)qdev->rxbuf;
		u32 ver = le32_to_cpu(hdr[0]), size = le32_to_cpu(hdr[5]);
		size_t pkt;
		int rc;

		if (ver != 1 || size > QRTR_SMD_STREAM_BUF - QRTR_V1_HDR_LEN) {
			dev_err(qdev->dev, "bad stream header (ver %u size %u), resync\n", ver, size);
			qdev->rxlen = 0;
			break;
		}
		pkt = QRTR_V1_HDR_LEN + ALIGN(size, 4);
		if (qdev->rxlen < pkt)
			break;
		rc = qrtr_endpoint_post(&qdev->ep, qdev->rxbuf, pkt);
		if (rc)
			dev_err(qdev->dev, "ipcrouter packet type %u dropped: %d\n", le32_to_cpu(hdr[1]), rc);
		qdev->rxlen -= pkt;
		memmove(qdev->rxbuf, qdev->rxbuf + pkt, qdev->rxlen);
	}
	return 0;
}
""")
rep(r"""	if (!qdev)
		return -EAGAIN;

	rc = qrtr_endpoint_post""", r"""	if (!qdev)
		return -EAGAIN;

	if (qdev->stream)
		return qcom_smd_qrtr_stream_rx(qdev, data, len);

	rc = qrtr_endpoint_post""")
rep(r"""	qdev->ep.xmit = qcom_smd_qrtr_send;
""", r"""	qdev->ep.xmit = qcom_smd_qrtr_send;
	qdev->stream = rpdev->id.driver_data == 1;
	if (qdev->stream) {
		qdev->rxbuf = devm_kmalloc(&rpdev->dev, QRTR_SMD_STREAM_BUF, GFP_KERNEL);
		if (!qdev->rxbuf)
			return -ENOMEM;
		dev_info(&rpdev->dev, "IPC router over SMD stream\n");
	}
""")
rep(r"""	{ "IPCRTR" },
""", r"""	{ "IPCRTR" },
	{ .name = "IPCROUTER", .driver_data = 1 },	/* MSM8960 modem: stream channel */
""")
open(p, "w").write(s)
print("smd.c patched")
