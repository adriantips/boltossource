import { ArrowDown, Download as DownloadIcon, HardDrive, Usb, Zap } from 'lucide-react'
import { ArrowLink, Button, Container, SectionHead } from '@/components/site/Blocks'
import { MaskLines, Reveal } from '@/components/site/Reveal'
import { Shot } from '@/components/site/Shot'
import { hasShot, shotSize, shotSrc } from '@/data/shots'
import { thunder, thunderDownloads, thunderFeatures, thunderLimits, thunderNumbers, thunderSteps } from '@/data/thunder'
import { cn } from '@/lib/utils'

const icons = { 'thunder-iso': HardDrive, 'thunder-usb': Usb } as const

export default function Thunder() {
  return (
    <>
      <Hero />
      <Numbers />
      <Features />
      <Install />
      <Limits />
      <Cta />
    </>
  )
}

function Hero() {
  const iso = thunderDownloads[0]
  const size = shotSize('thunder_desktop')
  return (
    <section className="relative overflow-hidden pt-36 pb-24 sm:pt-44 sm:pb-32">
      <div className="grid-bg fade-edges pointer-events-none absolute inset-0 opacity-50" />
      <Container className="relative">
        <Reveal>
          <p className="inline-flex items-center rounded-full border border-white/15 bg-black/40 px-4 py-1.5 backdrop-blur">
            <span className="font-mono text-[11.5px] text-smoke">New in {thunder.dates} · for x86-64 PCs</span>
          </p>
        </Reveal>
        <h1 className="display mt-8 text-[clamp(3.6rem,14vw,14rem)] !leading-[0.9]">
          <MaskLines lines={[<>Thunder<span className="serif-i text-smoke">OS.</span></>]} delay={0.1} />
        </h1>
        <div className="mt-10 grid gap-10 lg:grid-cols-[1.3fr_1fr] lg:items-end">
          <Reveal delay={0.35}>
            <p className="max-w-2xl text-[clamp(1.1rem,1.7vw,1.4rem)] leading-relaxed text-white/80">
              A desktop for every day, on a kernel written from scratch. It runs the Firefox, Minecraft and VS Code you already know,
              and leaves out what you don’t need.
            </p>
          </Reveal>
          <Reveal delay={0.5} className="flex flex-wrap gap-3 lg:justify-end">
            <Button to={iso.href} download><DownloadIcon className="size-4" /> Download <span className="text-black/50">{iso.size}</span></Button>
            <a href="#install" className="inline-flex h-12 items-center gap-2 rounded-full border border-line-strong px-6 text-[14px] font-medium text-white transition-colors hover:border-white hover:bg-white/5">
              How to install <ArrowDown className="size-4" />
            </a>
          </Reveal>
        </div>
        {hasShot('thunder_desktop') && (
          <Reveal delay={0.2} className="mt-16 sm:mt-24">
            <img src={shotSrc('thunder_desktop')} alt="The ThunderOS desktop: a dark mountain ridge with a yellow bolt, and a slim panel along the bottom"
              width={size.w} height={size.h} className="block h-auto w-full rounded-xl border border-white/12" />
          </Reveal>
        )}
      </Container>
    </section>
  )
}

function Numbers() {
  return (
    <section className="pb-24 sm:pb-32">
      <Container>
        <div className="grid grid-cols-1 border-t border-l border-line sm:grid-cols-2 lg:grid-cols-4">
          {thunderNumbers.map((n, i) => (
            <Reveal key={n.label} delay={i * 0.08} className="border-r border-b border-line p-6 sm:p-9">
              <div className="display text-[clamp(2.4rem,3.7vw,3.6rem)] whitespace-nowrap tabular-nums">
                {n.value}{n.unit && <span className="ml-1 text-[0.45em] text-fog">{n.unit}</span>}
              </div>
              <p className="mt-4 text-[14px] leading-snug text-smoke">{n.label}</p>
            </Reveal>
          ))}
        </div>
      </Container>
    </section>
  )
}

function Features() {
  const shots = thunderFeatures.map(f => f.shot!).filter(s => s && hasShot(s))
  return (
    <section className="py-12 sm:py-24">
      <Container>
        <SectionHead n="01" eyebrow="What it’s like" title={<>Quiet, quick, <span className="serif-i text-smoke">and yours.</span></>} />
        <div className="mt-16 space-y-20 sm:mt-24 sm:space-y-28">
          {thunderFeatures.map((f, i) => {
            const pic = f.shot && f.shot !== 'thunder_desktop' && hasShot(f.shot)
            return (
              <div key={f.title} className={cn('grid items-center gap-8 lg:gap-16', pic && (i % 2 ? 'lg:grid-cols-[1.5fr_1fr]' : 'lg:grid-cols-[1fr_1.5fr]'))}>
                <Reveal className={cn(pic && i % 2 && 'lg:order-2')}>
                  <h3 className="text-[clamp(1.8rem,3vw,2.6rem)] font-medium tracking-[-0.035em]">{f.title}</h3>
                  <p className="mt-5 max-w-xl text-[16px] leading-relaxed text-smoke">{f.body}</p>
                </Reveal>
                {pic && <Reveal delay={0.1} className={cn(i % 2 && 'lg:order-1')}><Shot k={f.shot!} colour caption={false} list={shots} /></Reveal>}
              </div>
            )
          })}
        </div>
      </Container>
    </section>
  )
}

function Install() {
  return (
    <section id="install" className="scroll-mt-24 border-t border-line py-24 sm:py-32">
      <Container>
        <SectionHead n="02" eyebrow="Getting it" title={<>Two images, <span className="serif-i text-smoke">four steps.</span></>} />
        <div className="mt-16 grid gap-4 lg:grid-cols-2">
          {thunderDownloads.map((d, i) => {
            const Icon = icons[d.id as keyof typeof icons]
            return (
              <Reveal key={d.id} delay={i * 0.08}>
                <a href={d.href} className={cn('group flex h-full flex-col rounded-3xl border p-7 transition-all duration-500 sm:p-9', i ? 'border-line bg-ash hover:border-white/40' : 'border-white bg-white text-black hover:bg-white/90')}>
                  <div className="flex items-center justify-between">
                    <Icon className="size-7" strokeWidth={1.4} />
                    <span className={cn('font-mono text-[11px]', i ? 'text-fog' : 'text-black/50')}>{d.size}</span>
                  </div>
                  <h3 className="mt-12 text-[28px] font-medium tracking-[-0.035em]">{d.name}</h3>
                  <p className={cn('mt-1 font-mono text-[13px]', i ? 'text-fog' : 'text-black/60')}>{d.file}</p>
                  <p className={cn('mt-5 flex-1 text-[15px] leading-relaxed', i ? 'text-smoke' : 'text-black/70')}>{d.blurb}</p>
                  <p className={cn('mt-6 text-[12.5px]', i ? 'text-fog' : 'text-black/50')}>Best for: {d.bestFor}</p>
                </a>
              </Reveal>
            )
          })}
        </div>
        <ol className="mt-16 grid gap-px overflow-hidden rounded-3xl border border-line bg-line sm:grid-cols-2">
          {thunderSteps.map((s, i) => (
            <li key={s.t} className="bg-black p-7 sm:p-10">
              <p className="font-mono text-[11.5px] text-fog">STEP {i + 1}</p>
              <h3 className="mt-3 text-[22px] font-medium tracking-[-0.03em]">{s.t}</h3>
              <p className="mt-4 text-[15px] leading-relaxed text-smoke">{s.body}</p>
            </li>
          ))}
        </ol>
        <ArrowLink to={thunder.guide} className="mt-10">Everything about it, in the readme</ArrowLink>
      </Container>
    </section>
  )
}

function Limits() {
  return (
    <section className="py-12 sm:py-24">
      <Container>
        <SectionHead n="03" eyebrow="What it can’t do yet" title={<>Said plainly, <span className="serif-i text-smoke">up front.</span></>} />
        <div className="mt-14 grid gap-4 md:grid-cols-2">
          {thunderLimits.map((l, i) => (
            <Reveal key={i} delay={i * 0.05} className="rounded-2xl border border-line bg-ash p-7 text-[15px] leading-relaxed text-smoke">{l}</Reveal>
          ))}
        </div>
        <p className="mt-10 max-w-2xl text-[13.5px] leading-relaxed text-fog">
          The programs and libraries come from Debian and keep their own licences, and their source is at sources.debian.org. The Wi-Fi card’s firmware is Realtek’s. Firefox is a trademark of the Mozilla Foundation, Minecraft of Mojang.
          ThunderOS isn’t made or endorsed by any of them.
        </p>
      </Container>
    </section>
  )
}

function Cta() {
  const iso = thunderDownloads[0]
  return (
    <section className="relative overflow-hidden border-t border-line py-28 sm:py-36">
      <div className="grid-bg fade-edges pointer-events-none absolute inset-0 opacity-40" />
      <Container className="relative text-center">
        <Zap className="mx-auto size-10 text-white/70" strokeWidth={1.2} />
        <h2 className="display mt-6 text-[clamp(3rem,10vw,9rem)]"><MaskLines lines={[<>Try <span className="serif-i text-smoke">it.</span></>]} /></h2>
        <p className="mx-auto mt-8 max-w-lg text-[17px] leading-relaxed text-white/75">One USB stick, and nothing on your PC changes until you say so.</p>
        <div className="mt-10 flex flex-wrap justify-center gap-3">
          <Button to={iso.href} download><DownloadIcon className="size-4" /> {iso.file} <span className="text-black/50">{iso.size}</span></Button>
        </div>
      </Container>
    </section>
  )
}
