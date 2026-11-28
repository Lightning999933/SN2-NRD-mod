# this mod allows the games built in denoisers to be replaced with Nvidia's NRD denoiser 
## about the engines denoisers:
there are 2 seperate temporal denoisers the engine contains for UE5 features, 1 is for ***non per pixel noise*** (lumen GI), the other is for ***per pixel*** noise and is used for lumen AO, reflections and MegaLights
both of these denoisers are very basic, and dirt cheap to run, they do not truely take disoclusion or surface details into account, and their spatial filtering is very weak
## about NRD:
NRD has 3 seperate filters, this mod only uses the RELAX filter, which is the one nvidia intends to be used for direct illumination (MegaLights) and reflections (can also be used to denoise lumen AO)
#### it is a per pixel denoiser meaning it can not denoise lumen GI (neither can ray reconstruction, to be clear.)
### where could you have come across NRD before ?
#### NRD is the only non ML denoiser that can combat the noise real time path tracing creates, and is always the denoiser used when you disable RR and Path tracing is enabled
NRD is a lot more expensive than the engines built in denoisers, especially when you start stacking multiple passes of it on top of each other
denoising lumen reflections alone i measured about 2ms at native 1080p, denoising lumen AO added atleast 1ms on top of that, megalights 4ms while the engine denoisers for all of these combined would be less than 1..
#### its advantage is higher quality denoising
## known issues:
i havent yet figured out how to tune NRD properly, this means theres a lot of smearing and ghosting on plane surfaces..

# how to install:
extract the zip in the releases into the games main directory, and launch with the launch-NRD(/HWRT) cmd

### when using this with the HWRT restoration mod:
https://github.com/Lightning999933/Subnautica2-real-HWRT-restoration-mod - use the launch-HWRT.cmd, as that will launch the game with both HWRT and NRD enabled

#### confession: this mods code was created with the use of OpenAI's Codex, tuning, testing is done by hand, without its assistance
