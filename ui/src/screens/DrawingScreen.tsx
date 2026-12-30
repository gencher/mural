import { useEffect, useRef, useState } from 'react'
import { continueDrawing, getState, pauseDrawing, setPenDistance, swapPen } from '../api'
import type { BackendState } from '../types'
import { Card } from '../components/Card'
import { ProgressBar } from '../components/ProgressBar'
import { Button } from '../components/Button'
import { HoldButton } from '../components/HoldConfirmModal'
import { showAlert } from '../components/AlertModal'
import { PEN_POSITION_MAX, clampPenPosition, toPenPosition, toServoAngle } from '../penPosition'
import { describeNextSwap } from '../penSwap'

interface Props {
  state: BackendState
  onState: (state: BackendState) => void
}

const POLL_MS = 3000
/** While Mural is coming to a stop, which takes about a second */
const PAUSING_POLL_MS = 500

/** Shown while Mural draws or marks corners; returns to the workspace when it's done. */
export function DrawingScreen({ state, onState }: Props) {
  const [adjusting, setAdjusting] = useState(false)
  const [pauseBusy, setPauseBusy] = useState(false)
  const pause = state.pause ?? 'none'
  const pollMs = pause === 'pausing' ? PAUSING_POLL_MS : POLL_MS
  // The hold button fires once, so a failed request needs a new one
  const [swapAttempt, setSwapAttempt] = useState(0)
  // Changes whenever a pen adjustment, swap or pause request starts or ends, to tell polls that overlapped with one
  const adjustments = useRef(0)
  const mounted = useRef(true)

  useEffect(() => {
    let cancelled = false
    mounted.current = true
    let timer: ReturnType<typeof setTimeout>
    async function poll() {
      try {
        const before = adjustments.current
        const s = await getState()
        if (cancelled) return
        // A poll that overlapped with a pen adjustment may still have the old position
        if (before === adjustments.current) {
          onState(s)
          if (s.phase !== 'Drawing') return
        }
      } catch {
        // Keep trying: the bot is busy and may answer slowly
      }
      if (!cancelled) timer = setTimeout(poll, pollMs)
    }
    timer = setTimeout(poll, pollMs)
    return () => {
      cancelled = true
      mounted.current = false
      clearTimeout(timer)
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [pollMs])

  async function handlePause(request: () => Promise<BackendState>, what: string) {
    setPauseBusy(true)
    adjustments.current++
    try {
      const s = await request()
      if (mounted.current) onState(s)
    } catch (err) {
      if (mounted.current) showAlert(`Failed to ${what} the drawing: ${err instanceof Error ? err.message : err}`)
    }
    adjustments.current++
    setPauseBusy(false)
  }

  async function adjustPen(position: number) {
    setAdjusting(true)
    adjustments.current++
    try {
      const s = await setPenDistance(toServoAngle(position))
      if (mounted.current) onState(s)
    } catch (err) {
      if (mounted.current) showAlert(`Failed to adjust the pen: ${err instanceof Error ? err.message : err}`)
    }
    adjustments.current++
    setAdjusting(false)
  }

  async function handleSwapPen() {
    adjustments.current++
    try {
      const s = await swapPen()
      if (mounted.current) onState(s)
    } catch (err) {
      if (mounted.current) {
        setSwapAttempt((n) => n + 1)
        showAlert(`Failed to swap the pen: ${err instanceof Error ? err.message : err}`)
      }
    }
    adjustments.current++
  }

  const swap = state.penSwap
  if (swap?.status === 'moving' || swap?.status === 'waiting') {
    return (
      <Card
        title="Pen Swap"
        subtitle="The pen is lifted and Mural is moving to its park position. Have a new pen ready."
      >
        <ProgressBar label="Drawing paused" value={state.progress ?? 0} showValue />
        <div className="flex justify-center py-4">
          <div className="w-10 h-10 border-4 border-gray-700 border-t-cyan-500 rounded-full animate-spin" />
        </div>
      </Card>
    )
  }

  const nextSwap = swap ? describeNextSwap(swap) : null
  const marking = state.job === 'mark'
  const penPosition = toPenPosition(state.penDistance ?? PEN_POSITION_MAX)
  return (
    <Card
      title={marking ? 'Marking Corners' : pause === 'paused' ? 'Paused' : 'Drawing'}
      subtitle={marking ? 'Mural is marking the corners and will return home.' : pause === 'paused' ? "The pen is lifted and Mural stays where it is. Don't move it. If it's switched off now, it can resume the drawing later." : nextSwap ? 'Mural will move to its park position for pen swaps and when the drawing is finished.' : 'Mural will move to its park position when the drawing is finished.'}
    >
      {marking ? (
        <div className="flex justify-center py-4">
          <div className="w-10 h-10 border-4 border-gray-700 border-t-cyan-500 rounded-full animate-spin" />
        </div>
      ) : (
        <>
          <ProgressBar
            label={pause === 'paused' ? 'Drawing paused' : 'Progress'}
            value={state.progress ?? 0}
            animated={pause !== 'paused'}
            color="indigo"
            showValue
          />
          {pause === 'none' ? (
            // During a swap Mural waits anyway
            swap?.status !== 'returning' && (
              <Button variant="secondary" onClick={() => handlePause(pauseDrawing, 'pause')} disabled={pauseBusy}>
                Pause
              </Button>
            )
          ) : (
            <Button onClick={() => handlePause(continueDrawing, 'continue')} disabled={pauseBusy || pause === 'pausing'}>
              {pause === 'pausing' ? 'Pausing…' : 'Continue drawing'}
            </Button>
          )}
          {swap && pause === 'none' && (
            <div className="space-y-2">
              {(nextSwap || swap.status !== 'none') && (
                <div className="flex justify-between items-center gap-3">
                  <span className="text-xs sm:text-sm 2xl:text-base text-gray-400 uppercase tracking-wide">
                    {swap.status === 'returning' ? 'Pen swap' : 'Next pen swap'}
                  </span>
                  <span className="text-xs sm:text-sm 2xl:text-base text-gray-300">
                    {swap.status === 'returning'
                      ? 'returning to the drawing'
                      : swap.status === 'due'
                      ? 'after the current line'
                      : nextSwap}
                  </span>
                </div>
              )}
              {/* Also while a swap is due: that can wait for a long line, this only for the current move */}
              {swap.status !== 'returning' && (
                <HoldButton key={swapAttempt} label="Swap pen now" onConfirm={handleSwapPen} />
              )}
            </div>
          )}
          <div className="space-y-2">
            <div className="flex justify-between items-center">
              <span className="text-xs sm:text-sm 2xl:text-base text-gray-400 uppercase tracking-wide">Pen position</span>
              <span className="text-xs sm:text-sm 2xl:text-base text-gray-300 font-mono">{penPosition}</span>
            </div>
            <div className="flex gap-3">
              <Button
                variant="secondary"
                onClick={() => adjustPen(clampPenPosition(penPosition - 1))}
                disabled={adjusting || penPosition <= 0}
              >
                −1
              </Button>
              <Button
                variant="secondary"
                onClick={() => adjustPen(clampPenPosition(penPosition + 1))}
                disabled={adjusting || penPosition >= PEN_POSITION_MAX}
              >
                +1
              </Button>
            </div>
            <p className="text-xs sm:text-sm text-gray-500">+1 moves the pen closer to the wall, −1 further away.</p>
          </div>
        </>
      )}
    </Card>
  )
}
