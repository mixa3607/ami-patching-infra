import UI from './ui.js';

window.addEventListener('load', () => {
    const statusBar = document.createElement('div');
    statusBar.id = 'imb760_status_bar';
    statusBar.setAttribute('role', 'status');
	const connectionStatus = document.createElement('span');
	connectionStatus.className = 'imb760_status_item';
    const hostStatus = document.createElement('span');
    hostStatus.className = 'imb760_status_item';
    const frameRate = document.createElement('span');
    frameRate.className = 'imb760_status_metric';
    const cursorPosition = document.createElement('span');
    cursorPosition.className = 'imb760_status_metric';
    statusBar.append(connectionStatus, hostStatus, frameRate, cursorPosition);
    document.getElementById('noVNC_container').before(statusBar);

	const setStatus = (element, state, text) => {
		element.dataset.state = state;
		element.textContent = text;
	};
    const refreshStatus = async () => {
		const connected = document.documentElement.classList.contains('noVNC_connected');
		setStatus(connectionStatus, connected ? 'active' : 'unavailable',
			connected ? 'KVM connected' : 'KVM reconnecting');
		try {
			const response = await fetch('/kvm/status', { cache: 'no-store' });
			if (!response.ok) throw Error(response.status);
			const status = await response.json();
			setStatus(hostStatus, status.video === 'active' ? 'active' : 'unavailable',
				status.video === 'active' ? 'Host video active' : 'Host video unavailable');
		} catch {
			setStatus(hostStatus, 'unavailable', 'Host status unavailable');
		}
    };
    let frameCount = 0;
    let lastFrameCount = 0;
    let observedRfb;
    const observeFrames = () => {
        if (observedRfb === UI.rfb) return;
        observedRfb = UI.rfb;
        frameCount = 0;
        lastFrameCount = 0;
        if (observedRfb) observedRfb.addEventListener('framebufferupdate', () => frameCount++);
    };
    const updateFrameRate = () => {
        observeFrames();
        const rate = frameCount - lastFrameCount;
        lastFrameCount = frameCount;
        frameRate.textContent = `${rate} FPS`;
    };
    document.getElementById('noVNC_container').addEventListener('pointermove', (event) => {
        const canvas = event.currentTarget.querySelector('canvas');
        if (!canvas) return;
        const bounds = canvas.getBoundingClientRect();
        if (!bounds.width || !bounds.height) return;
        const x = Math.max(0, Math.min(canvas.width - 1,
            Math.floor((event.clientX - bounds.left) * canvas.width / bounds.width)));
        const y = Math.max(0, Math.min(canvas.height - 1,
            Math.floor((event.clientY - bounds.top) * canvas.height / bounds.height)));
        cursorPosition.textContent = `Cursor ${x}, ${y}`;
    });
    document.getElementById('noVNC_container').addEventListener('pointerleave', () => {
        cursorPosition.textContent = 'Cursor --, --';
    });
    refreshStatus();
    setInterval(refreshStatus, 2000);
    updateFrameRate();
    setInterval(updateFrameRate, 1000);

    const clipboard = document.getElementById('noVNC_clipboard_text');
    const pasteButton = document.createElement('button');
    pasteButton.type = 'button';
    pasteButton.id = 'imb760_paste_button';
    pasteButton.textContent = 'Type Clipboard';
    const pasteStatus = document.createElement('p');
    pasteStatus.id = 'imb760_paste_status';
    const updatePasteStatus = () => {
        const text = clipboard.value;
        const bytes = new TextEncoder().encode(text).length;
        const replaced = [...text].filter((character) => character.codePointAt(0) > 0x7f).length;
        if (bytes > 16 * 1024) {
            pasteButton.disabled = true;
            pasteStatus.textContent = `${bytes} bytes exceeds the 16 KiB limit`;
        } else {
            pasteButton.disabled = false;
            pasteStatus.textContent = `${bytes} bytes${replaced ? `; ${replaced} non-ASCII characters become ?` : ''}`;
        }
    };
    clipboard.addEventListener('input', updatePasteStatus);
    pasteButton.addEventListener('click', () => {
        UI.clipboardSend();
        pasteStatus.textContent = 'Sent to BMC';
    });
    clipboard.insertAdjacentElement('afterend', pasteButton);
    pasteButton.insertAdjacentElement('afterend', pasteStatus);
    updatePasteStatus();

    const postButton = document.createElement('input');
    postButton.type = 'image';
    postButton.id = 'imb760_post_button';
    postButton.src = 'app/images/info.svg';
    postButton.alt = 'POST';
    postButton.title = 'POST code history';
    postButton.className = 'noVNC_button';
    const postPanel = document.createElement('section');
    postPanel.id = 'imb760_post_panel';
    const postTitle = document.createElement('strong');
    postTitle.textContent = 'POST code history';
    const postRefresh = document.createElement('button');
    postRefresh.type = 'button';
    postRefresh.textContent = 'Refresh';
    const postOutput = document.createElement('pre');
    postPanel.append(postTitle, postRefresh, postOutput);
    document.getElementById('noVNC_control_bar').append(postButton, postPanel);

    const postLabels = {
        'a0': 'IDE initialization', 'a1': 'IDE reset', 'a2': 'IDE detect', 'a3': 'IDE enable',
        'a8': 'Setup verification', 'a9': 'Setup start', 'aa': 'Setup input wait',
        'b0': 'Runtime services', 'b1': 'Runtime services', 'b3': 'Memory test', 'b4': 'USB hot plug',
        'b6': 'NVRAM configuration', 'b7': 'NVRAM configuration', 'b8': 'Password check',
        'ba': 'CPU initialization', 'bb': 'CPU initialization', 'bc': 'AP initialization',
        'bf': 'CPU initialization', 'c7': 'OEM initialization', 'd0': 'CPU initialization',
        'e0': 'SMM initialization', 'e1': 'SMM initialization', 'e9': 'SMM initialization',
        'ef': 'SMM initialization', '90': 'PCI bus initialization', '91': 'PCI bus initialization',
        '92': 'PCI bus initialization', '94': 'PCI bus initialization', '95': 'PCI bus initialization',
        '96': 'PCI bus initialization', '97': 'PCI bus initialization', '98': 'PCI bus initialization',
        '99': 'PCI bus initialization', '9a': 'PCI bus initialization', '9c': 'PCI bus initialization',
    };
    const codesFrom = (text) => [...text.matchAll(/0x([0-9a-f]{2})/gi)].map((match) => match[1].toLowerCase());
    const transitions = (codes) => codes.filter((code, index) => index === 0 || code !== codes[index - 1]);
    const renderHistory = (name, codes) => {
        const decoded = transitions(codes).map((code) => `0x${code.toUpperCase()} ${postLabels[code] || 'Unmapped'}`);
        return `${name}: ${codes.length} samples\nRaw: ${codes.map((code) => `0x${code}`).join(' ')}\nChanges:\n${decoded.join('\n')}`;
    };
    const refreshPostCodes = async () => {
        postRefresh.disabled = true;
        postOutput.textContent = 'Reading BMC snoop history...';
        try {
            const response = await fetch('/post-codes', { cache: 'no-store' });
            if (!response.ok) throw Error(`POST endpoint returned ${response.status}`);
            const sections = (await response.text()).split('Previous Post Codes are ...');
            const current = codesFrom(sections[0]);
            const previous = codesFrom(sections[1] || '');
            postOutput.textContent = `${renderHistory('Current', current)}\n\n${renderHistory('Previous', previous)}`;
        } catch (error) {
            postOutput.textContent = `POST history unavailable: ${error.message}`;
        } finally {
            postRefresh.disabled = false;
        }
    };
    postButton.addEventListener('click', () => {
        vmediaPanel.classList.remove('imb760_open');
        postPanel.classList.toggle('imb760_open');
        if (postPanel.classList.contains('imb760_open')) refreshPostCodes();
    });
    postRefresh.addEventListener('click', refreshPostCodes);

    /* Virtual Media toolbar button & panel */
    const vmediaButton = document.createElement('input');
    vmediaButton.type = 'image';
    vmediaButton.id = 'imb760_vmedia_button';
    vmediaButton.src = 'app/images/media.svg';
    vmediaButton.alt = 'Virtual Media';
    vmediaButton.title = 'Virtual Media (CD / Hard Disk)';
    vmediaButton.className = 'noVNC_button';

    const vmediaPanel = document.createElement('section');
    vmediaPanel.id = 'imb760_vmedia_panel';
    const vmediaHeader = document.createElement('div');
    vmediaHeader.className = 'imb760_vm_header';
    const vmediaTitle = document.createElement('strong');
    vmediaTitle.textContent = 'Virtual Media (Native iUSB)';
    const vmediaRefreshBtn = document.createElement('button');
    vmediaRefreshBtn.type = 'button';
    vmediaRefreshBtn.textContent = 'Refresh';
    vmediaHeader.append(vmediaTitle, vmediaRefreshBtn);

    const vmediaNotice = document.createElement('p');
    vmediaNotice.className = 'imb760_vm_notice';
    vmediaPanel.append(vmediaHeader, vmediaNotice);

    const formatBytes = (bytes) => {
        if (!bytes) return '0 B';
        const units = ['B', 'KiB', 'MiB', 'GiB', 'TiB'];
        let value = bytes;
        let idx = 0;
        while (value >= 1024 && idx < units.length - 1) {
            value /= 1024;
            idx++;
        }
        return `${value.toFixed(idx === 0 ? 0 : 1)} ${units[idx]}`;
    };

    const driveCards = {};
    const buildDriveCard = (driveKey, title, placeholder) => {
        const card = document.createElement('div');
        card.className = 'imb760_vm_card';

        const head = document.createElement('div');
        head.className = 'imb760_vm_card_head';
        const h = document.createElement('strong');
        h.textContent = title;
        const badge = document.createElement('span');
        badge.className = 'imb760_vm_badge';
        badge.textContent = 'Empty';
        head.append(h, badge);

        const meta = document.createElement('div');
        meta.className = 'imb760_vm_meta';

        const urlRow = document.createElement('div');
        urlRow.className = 'imb760_vm_row';
        const urlInput = document.createElement('input');
        urlInput.type = 'text';
        urlInput.placeholder = placeholder;
        const mountBtn = document.createElement('button');
        mountBtn.type = 'button';
        mountBtn.textContent = 'Mount';
        const ejectBtn = document.createElement('button');
        ejectBtn.type = 'button';
        ejectBtn.textContent = 'Eject';
        ejectBtn.disabled = true;
        urlRow.append(urlInput, mountBtn, ejectBtn);

        let rwCheck = null;
        let rwRow = null;
        if (driveKey === 'hd') {
            rwRow = document.createElement('label');
            rwRow.className = 'imb760_vm_check';
            rwCheck = document.createElement('input');
            rwCheck.type = 'checkbox';
            rwRow.append(rwCheck, document.createTextNode(' Allow write (local/uploaded HD only)'));
        }

        const uploadRow = document.createElement('div');
        uploadRow.className = 'imb760_vm_row';
        const fileInput = document.createElement('input');
        fileInput.type = 'file';
        const uploadBtn = document.createElement('button');
        uploadBtn.type = 'button';
        uploadBtn.textContent = 'Upload ≤32 MiB';
        uploadRow.append(fileInput, uploadBtn);

        card.append(head, meta, urlRow);
        if (rwRow) card.append(rwRow);
        card.append(uploadRow);
        vmediaPanel.append(card);

        const setBusy = (busy) => {
            mountBtn.disabled = busy;
            uploadBtn.disabled = busy;
            if (busy) ejectBtn.disabled = true;
        };

        mountBtn.addEventListener('click', async () => {
            const source = urlInput.value.trim();
            if (!source) {
                vmediaNotice.textContent = `Enter an http:// URL or /path for ${title}.`;
                return;
            }
            setBusy(true);
            vmediaNotice.textContent = `Mounting ${title}...`;
            try {
                const params = new URLSearchParams({
                    drive: driveKey,
                    source,
                    readonly: (rwCheck && rwCheck.checked) ? '0' : '1',
                });
                const res = await fetch('/vmedia/mount', {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
                    body: params.toString(),
                    cache: 'no-store',
                });
                const data = await res.json();
                if (!res.ok) throw Error(data.error || `HTTP ${res.status}`);
                vmediaNotice.textContent = `${title} mounted.`;
                renderVmediaStatus(data);
            } catch (err) {
                vmediaNotice.textContent = `Mount error: ${err.message}`;
                await refreshVmedia();
            } finally {
                setBusy(false);
            }
        });

        ejectBtn.addEventListener('click', async () => {
            setBusy(true);
            vmediaNotice.textContent = `Ejecting ${title}...`;
            try {
                const params = new URLSearchParams({ drive: driveKey });
                const res = await fetch('/vmedia/unmount', {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
                    body: params.toString(),
                    cache: 'no-store',
                });
                const data = await res.json();
                if (!res.ok) throw Error(data.error || `HTTP ${res.status}`);
                vmediaNotice.textContent = `${title} ejected.`;
                renderVmediaStatus(data);
            } catch (err) {
                vmediaNotice.textContent = `Eject error: ${err.message}`;
            } finally {
                setBusy(false);
            }
        });

        uploadBtn.addEventListener('click', async () => {
            const file = fileInput.files && fileInput.files[0];
            if (!file) {
                vmediaNotice.textContent = `Select a file to upload for ${title}.`;
                return;
            }
            if (file.size > 32 * 1024 * 1024) {
                vmediaNotice.textContent = `File exceeds 32 MiB upload limit — use HTTP URL streaming instead.`;
                return;
            }
            setBusy(true);
            vmediaNotice.textContent = `Uploading ${file.name} (${formatBytes(file.size)})...`;
            try {
                const params = new URLSearchParams({
                    drive: driveKey,
                    name: file.name,
                    readonly: (rwCheck && rwCheck.checked) ? '0' : '1',
                });
                const res = await fetch(`/vmedia/upload?${params.toString()}`, {
                    method: 'POST',
                    headers: { 'Content-Type': 'application/octet-stream' },
                    body: file,
                    cache: 'no-store',
                });
                const data = await res.json();
                if (!res.ok) throw Error(data.error || `HTTP ${res.status}`);
                vmediaNotice.textContent = `Uploaded & mounted ${file.name}.`;
                fileInput.value = '';
                renderVmediaStatus(data);
            } catch (err) {
                vmediaNotice.textContent = `Upload error: ${err.message}`;
                await refreshVmedia();
            } finally {
                setBusy(false);
            }
        });

        driveCards[driveKey] = { badge, meta, urlInput, ejectBtn };
    };

    buildDriveCard('cd', 'Virtual CD/DVD', 'http://host:8000/image.iso or /path/image.iso');
    buildDriveCard('hd', 'Virtual Hard Disk', 'http://host:8000/disk.img or /path/disk.img');
    document.getElementById('noVNC_control_bar').append(vmediaButton, vmediaPanel);

    const renderVmediaStatus = (data) => {
        if (!data || !data.drives) return;
        for (const key of ['cd', 'hd']) {
            const info = data.drives[key];
            const card = driveCards[key];
            if (!info || !card) continue;
            if (info.mounted) {
                card.badge.dataset.state = 'mounted';
                card.badge.textContent = `Mounted (LUN #${info.usb_slot}, ${info.readonly ? 'RO' : 'RW'})`;
                card.meta.textContent = `${info.source} · ${formatBytes(info.size_bytes)} · R ${formatBytes(info.bytes_read)}` +
                    (info.bytes_written ? ` / W ${formatBytes(info.bytes_written)}` : '');
                card.ejectBtn.disabled = false;
            } else {
                card.badge.dataset.state = 'empty';
                card.badge.textContent = 'Empty';
                card.meta.textContent = info.error ? `Last status: ${info.error}` : 'No image attached';
                card.ejectBtn.disabled = true;
            }
        }
    };

    const refreshVmedia = async () => {
        try {
            const res = await fetch('/vmedia/status', { cache: 'no-store' });
            if (!res.ok) throw Error(`HTTP ${res.status}`);
            renderVmediaStatus(await res.json());
        } catch (err) {
            vmediaNotice.textContent = `Virtual Media status unavailable: ${err.message}`;
        }
    };

    let vmediaTimer = null;
    vmediaButton.addEventListener('click', () => {
        postPanel.classList.remove('imb760_open');
        const open = vmediaPanel.classList.toggle('imb760_open');
        if (open) {
            vmediaNotice.textContent = '';
            refreshVmedia();
            if (!vmediaTimer) vmediaTimer = setInterval(refreshVmedia, 2000);
        } else if (vmediaTimer) {
            clearInterval(vmediaTimer);
            vmediaTimer = null;
        }
    });
    vmediaRefreshBtn.addEventListener('click', refreshVmedia);
});
