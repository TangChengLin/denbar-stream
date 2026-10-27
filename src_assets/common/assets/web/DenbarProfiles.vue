<template>
  <Navbar />
  <main class="container py-4">
    <h1>{{ $t('denbar.title') }}</h1>
    <p>{{ $t('denbar.not_measured') }}</p>
    <p>{{ $t('denbar.requested_encoder') }}: {{ host.activeProfile?.encoder || 'unknown' }} ·
      {{ $t('denbar.actual_encoder') }}: {{ host.selection?.actualEncoder || 'unknown' }}</p>
    <p>{{ $t('denbar.revision') }}: {{ host.activeProfile?.revision || '—' }}</p>
    <table class="table">
      <thead><tr><th>{{ $t('denbar.mode') }}</th><th>{{ $t('denbar.bitrate') }}</th><th>{{ $t('denbar.qualification') }}</th></tr></thead>
      <tbody>
        <tr v-for="mode in host.activeProfile?.allowedModes || []" :key="`${mode.codec}-${mode.width}-${mode.height}-${mode.fps}`">
          <td>{{ mode.codec }} {{ mode.width }} × {{ mode.height }} @ {{ mode.fps }}</td>
          <td>{{ mode.maxBitrateKbps }} Kbps</td>
          <td>{{ mode.qualification }} {{ mode.qualificationId }}</td>
        </tr>
      </tbody>
    </table>
    <p v-if="host.restartPending || (host.busy && !host.canApply)">{{ $t('denbar.busy') }}</p>
    <p v-if="error" class="alert alert-danger" role="alert">{{ error }}</p>
    <p v-if="applied" class="alert alert-success">{{ $t('denbar.applied') }}</p>
    <form @submit.prevent="apply">
      <label for="denbar-profile" class="form-label">{{ $t('denbar.editor') }}</label>
      <textarea id="denbar-profile" v-model="editor" class="form-control font-monospace" rows="16" spellcheck="false"></textarea>
      <div class="d-flex gap-2 mt-3">
        <button data-test="apply" class="btn btn-primary" :disabled="!canApply">{{ $t('denbar.apply') }}</button>
        <button type="button" class="btn btn-secondary" :disabled="applying" @click="refresh">{{ $t('denbar.refresh') }}</button>
        <a data-test="export" class="btn btn-outline-secondary" href="/api/denbar/host-profile" download="host-profile.json">{{ $t('denbar.export') }}</a>
      </div>
    </form>
  </main>
</template>

<script>
import Navbar from './Navbar.vue'
import { apiFetch } from './fetch_utils'

export default {
  components: { Navbar },
  data() {
    return { host: {}, editor: '{}', loaded: false, applying: false, applied: false, error: '', disposed: false }
  },
  computed: {
    /** @brief Respect the server's explicit repair allowance without bypassing pending restart or transport ownership. */
    canApply() { return this.loaded && !this.applying && !this.host.restartPending && (this.host.canApply ?? !this.host.busy) },
  },
  mounted() { this.refresh() },
  beforeUnmount() { this.disposed = true },
  methods: {
    /** @brief Load authenticated host state without discarding an unsaved editor during restart polling. */
    async readHost() {
      const response = await apiFetch('/api/denbar/profiles')
      if (!response.ok) throw new Error(`HTTP ${response.status}`)
      const state = await response.json()
      if (!this.disposed) this.host = state
      return state
    },
    /** @brief Explicitly refresh the editor and retain any persisted restart or rollback failure. */
    async refresh() {
      try {
        const state = await this.readHost()
        if (this.disposed) return
        this.editor = JSON.stringify(state.activeProfile || {
          schemaVersion: 1, id: 'default', revision: 'draft', capture: 'ddx',
          encoder: ['quicksync', 'nvenc'].includes(state.selection?.actualEncoder) ? state.selection.actualEncoder : 'quicksync',
          adapterName: '', outputId: '', requireHardware: true, allowExperimental: false,
          allowedModes: [{ codec: 'hevc', width: 1920, height: 1080, fps: 60, maxBitrateKbps: 40000,
            qualification: 'Experimental', qualificationId: '' }],
        }, null, 2)
        this.error = state.error || ''
        this.loaded = true
      } catch (error) {
        this.error = error.message
        this.loaded = false
      }
    },
    /** @brief Apply against the observed revision and wait for confirmed startup, keeping errors visible. */
    async apply() {
      if (!this.canApply) return
      this.error = ''
      this.applied = false
      let profile
      try { profile = JSON.parse(this.editor) } catch {
        this.error = this.$t('denbar.invalid_json')
        return
      }
      this.applying = true
      try {
        const response = await apiFetch('/api/denbar/profiles/apply', {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ expectedRevision: this.host.activeProfile?.revision || '', profile }),
        })
        const result = await response.json()
        if (!response.ok) {
          throw new Error(result.error === 'revision_conflict' ? this.$t('denbar.stale') : result.error || `HTTP ${response.status}`)
        }
        this.host.restartPending = true
        await this.waitForRestart(result.profileRevision)
      } catch (error) {
        if (!this.disposed) this.error = error.message
      } finally {
        if (!this.disposed) this.applying = false
      }
    },
    /**
     * @brief Confirm the new revision after restart; a request acceptance is not startup success.
     * @param {string} revision Expected new profile revision.
     */
    async waitForRestart(revision) {
      for (let attempt = 0; attempt < 30 && !this.disposed; attempt++) {
        await new Promise(resolve => window.setTimeout(resolve, 1000))
        if (this.disposed) return
        let state
        try { state = await this.readHost() } catch { continue }
        if (state.error) throw new Error(state.error)
        if (!state.restartPending && state.activeProfile?.revision === revision) {
          this.applied = true
          this.editor = JSON.stringify(state.activeProfile, null, 2)
          return
        }
      }
      if (!this.disposed) throw new Error(this.$t('denbar.restart_failed'))
    },
  },
}
</script>
