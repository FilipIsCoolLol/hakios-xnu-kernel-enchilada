/* Enchilada microphone bring-up: SLIMbus service only. Included by adsp845.c.
 * No capture is advertised until NGD/BAM, WCD9340 routing and PCM capture exist.
 * References and limits: docs/enchilada-microphone-bluetooth-20261220.md.
 */
static int mic845_probe_state;
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, mic845_probe_state, CTLFLAG_RD | CTLFLAG_LOCKED,
    &mic845_probe_state, 0, "SLIMbus microphone probe: 0 off, 1 service, 2 selected, 3 powered, 4 released; negative errno on failure");

static bool mic845_request(uint32_t node, uint32_t port, uint16_t message,
    uint32_t value, uint32_t option)
{
	static uint16_t transaction;
	uint8_t request[21];
	uint16_t result = 0xffff, error = 0xffff;
	uint16_t id = ++transaction;
	if (id == 0) id = ++transaction;
	mic845_qmi_request(request, id, message, value, option);
	lck_mtx_lock(&mic845_qmi_lock);
	qmi_replied = false;
	qmi_reply_length = 0;
	qmi_expected_node = node; qmi_expected_port = port;
	qmi_expected_transaction = id; qmi_expected_message = message;
	qmi_waiting = true;
	lck_mtx_unlock(&mic845_qmi_lock);
	int sent = qrtr_out_packet(QRTR_DATA, QMI_OUR_PORT, node, port, request, sizeof(request));
	bool valid = false;
	for (unsigned ms = 0; sent == 0 && ms < 1000; ms++) {
		lck_mtx_lock(&mic845_qmi_lock);
		if (qmi_replied) {
			valid = mic845_qmi_result(qmi_reply, qmi_reply_length, id, message, &result, &error);
			lck_mtx_unlock(&mic845_qmi_lock);
			break;
		}
		lck_mtx_unlock(&mic845_qmi_lock);
		sleep_ms(1);
	}
	lck_mtx_lock(&mic845_qmi_lock);
	qmi_waiting = false;
	lck_mtx_unlock(&mic845_qmi_lock);
	tell("mic845: QMI %#x txn %u: send=%d valid=%u result=%u error=%u\n",
	    message, id, sent, valid, result, error);
	return sent == 0 && valid && result == 0 && error == 0;
}

/* Optional, on the audio startup thread after APR discovery; no codec MMIO. */
static void mic845_probe(void)
{
	uint32_t asked = 0, node = 0, port = 0;
	PE_parse_boot_argn("enchilada_mic", &asked, sizeof(asked));
	if (asked == 0) return;
	if (asked != 1) {
		mic845_probe_state = -EINVAL;
		tell("mic845: enchilada_mic=%u unsupported: only stage 1 SLIMbus probe is implemented\n", asked);
		return;
	}
	for (unsigned ms = 0; ms < 1000 && node == 0; ms++) {
		lck_mtx_lock(&mic845_qmi_lock);
		for (unsigned n = 0; n < sizeof(qrtr_servers) / sizeof(qrtr_servers[0]); n++) {
			if (qrtr_servers[n].there && qrtr_servers[n].service == 0x301 &&
			    (qrtr_servers[n].instance & 0xff) == 1) {
				node = qrtr_servers[n].node; port = qrtr_servers[n].port;
				break;
			}
		}
		lck_mtx_unlock(&mic845_qmi_lock);
		if (node == 0) sleep_ms(1);
	}
	if (node == 0) {
		mic845_probe_state = -ENXIO;
		tell("mic845: no ADSP SLIMbus QMI service 0x301/v1: codec registers untouched\n");
		return;
	}
	mic845_probe_state = 1;
	tell("mic845: SLIMbus QMI service node %u port %u; selecting NGD 1 (instance 0), ADSP master\n", node, port);
	if (!mic845_request(node, port, 0x20, 0, 2)) {
		mic845_probe_state = -EIO;
		return;
	}
	mic845_probe_state = 2;
	bool powered = mic845_request(node, port, 0x21, 2, 1);
	if (powered) mic845_probe_state = 3;
	/* A timeout can mean the DSP powered up but the response was lost. Always release the vote. */
	bool released = mic845_request(node, port, 0x21, 1, 1);
	mic845_probe_state = powered && released ? 4 : -EIO;
	tell("mic845: probe powered=%u released=%u; PCM capture is NOT implemented: NGD/BAM and WCD9340 route required\n",
	    powered, released);
}
