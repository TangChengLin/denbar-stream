import { mount, flushPromises } from '@vue/test-utils'
import { afterEach, describe, expect, it, vi } from 'vitest'
import { apiFetch } from '../../src_assets/common/assets/web/fetch_utils'
import DenbarProfiles from '../../src_assets/common/assets/web/DenbarProfiles.vue'

vi.mock('../../src_assets/common/assets/web/fetch_utils', () => ({ apiFetch: vi.fn() }))
vi.mock('../../src_assets/common/assets/web/Navbar.vue', () => ({ default: { template: '<nav />' } }))

const profile = {
  schemaVersion: 1, id: 'lab', revision: 'r1', capture: 'ddx', encoder: 'quicksync',
  adapterName: '', outputId: '', requireHardware: true, allowExperimental: true,
  allowedModes: [{ codec: 'hevc', width: 2560, height: 1440, fps: 240, maxBitrateKbps: 100000,
    qualification: 'Experimental', qualificationId: '' }],
}

/** @brief Mount the real profile manager with controlled HTTP boundary responses. */
async function show(state = {}) {
  apiFetch.mockResolvedValue({ ok: true, json: async () => ({ activeProfile: profile, busy: false,
    restartPending: false, selection: { actualEncoder: 'unknown' }, ...state }) })
  const wrapper = mount(DenbarProfiles, { global: { stubs: { Navbar: true }, mocks: { $t: key => key } } })
  await flushPromises()
  return wrapper
}

afterEach(() => { vi.resetAllMocks(); vi.useRealTimers() })

describe('Denbar profile administration', () => {
  it('keeps requested mode, actual encoder and qualification separate', async () => {
    const wrapper = await show()
    expect(wrapper.text()).toContain('quicksync')
    expect(wrapper.text()).toContain('unknown')
    expect(wrapper.text()).toContain('2560')
    expect(wrapper.text()).toContain('Experimental')
    expect(wrapper.text()).toContain('denbar.not_measured')
    expect(wrapper.get('[data-test="export"]').attributes('href')).toBe('/api/denbar/host-profile')
    wrapper.unmount()
  })

  it.each([{ busy: true }, { restartPending: true }])('blocks apply while the host is occupied: %o', async state => {
    const wrapper = await show(state)
    expect(wrapper.get('[data-test="apply"]').element.disabled).toBe(true)
    wrapper.unmount()
  })

  it('posts the loaded revision and reports stale capabilities without changing the editor', async () => {
    const wrapper = await show()
    const original = wrapper.get('textarea').element.value
    apiFetch.mockResolvedValueOnce({ ok: false, status: 409, json: async () => ({ error: 'revision_conflict' }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    const [, options] = apiFetch.mock.calls.at(-1)
    expect(JSON.parse(options.body).expectedRevision).toBe('r1')
    expect(wrapper.get('[role="alert"]').text()).toContain('denbar.stale')
    expect(wrapper.get('textarea').element.value).toBe(original)
    wrapper.unmount()
  })

  it('retains a rollback error after restart instead of reporting apply success', async () => {
    vi.useFakeTimers()
    const wrapper = await show()
    apiFetch.mockResolvedValueOnce({ ok: true, json: async () => ({ profileRevision: 'r2', restartPending: true }) })
    apiFetch.mockResolvedValue({ ok: true, json: async () => ({ activeProfile: profile, busy: false,
      restartPending: false, error: 'Restart failed; previous profile restored' }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    await vi.advanceTimersByTimeAsync(1000)
    await flushPromises()
    expect(wrapper.get('[role="alert"]').text()).toContain('Restart failed')
    expect(wrapper.text()).not.toContain('denbar.applied')
    wrapper.unmount()
  })

  it('rejects invalid editor JSON before sending an apply request', async () => {
    const wrapper = await show()
    await wrapper.get('textarea').setValue('{')
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(apiFetch).toHaveBeenCalledTimes(1)
    expect(wrapper.get('[role="alert"]').text()).toContain('denbar.invalid_json')
    wrapper.unmount()
  })

  it('starts with an explicit unqualified profile when none is configured', async () => {
    const wrapper = await show({ activeProfile: null, selection: { actualEncoder: 'nvenc' } })
    const draft = JSON.parse(wrapper.get('textarea').element.value)
    expect(draft.schemaVersion).toBe(1)
    expect(draft.encoder).toBe('nvenc')
    expect(draft.requireHardware).toBe(true)
    expect(draft.allowExperimental).toBe(false)
    expect(draft.allowedModes[0].qualification).toBe('Experimental')
    wrapper.unmount()
  })

  it('permits authenticated repair only when the server explicitly allows it', async () => {
    const wrapper = await show({ busy: true, blocked: true, canApply: true, error: 'hardware unavailable' })
    expect(wrapper.get('[data-test="apply"]').element.disabled).toBe(false)
    apiFetch.mockResolvedValueOnce({ ok: false, status: 400, json: async () => ({ error: 'unsupported encoder' }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(apiFetch).toHaveBeenCalledTimes(2)
    expect(wrapper.get('[role="alert"]').text()).toBe('unsupported encoder')
    wrapper.unmount()
  })

  it('confirms the new revision only after startup survives a transient connection loss', async () => {
    vi.useFakeTimers()
    const wrapper = await show()
    apiFetch.mockResolvedValueOnce({ ok: true, json: async () => ({ profileRevision: 'r2', restartPending: true }) })
    apiFetch.mockRejectedValueOnce(new Error('restarting'))
    apiFetch.mockResolvedValue({ ok: true, json: async () => ({ activeProfile: { ...profile, revision: 'r2' }, restartPending: false }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    expect(wrapper.text()).not.toContain('denbar.applied')
    await vi.advanceTimersByTimeAsync(2000)
    await flushPromises()
    expect(wrapper.text()).toContain('denbar.applied')
    expect(JSON.parse(wrapper.get('textarea').element.value).revision).toBe('r2')
    wrapper.unmount()
  })

  it('reports restart timeout without declaring the saved revision active', async () => {
    vi.useFakeTimers()
    const wrapper = await show()
    apiFetch.mockResolvedValueOnce({ ok: true, json: async () => ({ profileRevision: 'r2', restartPending: true }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    await vi.advanceTimersByTimeAsync(30000)
    expect(wrapper.get('[role="alert"]').text()).toBe('denbar.restart_failed')
    expect(wrapper.text()).not.toContain('denbar.applied')
    wrapper.unmount()
  })

  it('disables mutation when state refresh fails', async () => {
    const wrapper = await show()
    apiFetch.mockResolvedValueOnce({ ok: false, status: 503 })
    await wrapper.get('button[type="button"]').trigger('click')
    await flushPromises()
    expect(wrapper.get('[data-test="apply"]').element.disabled).toBe(true)
    expect(wrapper.get('[role="alert"]').text()).toBe('HTTP 503')
    wrapper.unmount()
  })

  it('stops polling when the profile page is closed', async () => {
    vi.useFakeTimers()
    const wrapper = await show()
    apiFetch.mockResolvedValueOnce({ ok: true, json: async () => ({ profileRevision: 'r2', restartPending: true }) })
    await wrapper.get('form').trigger('submit')
    await flushPromises()
    wrapper.unmount()
    await vi.advanceTimersByTimeAsync(30000)
    expect(apiFetch).toHaveBeenCalledTimes(2)
  })
})
