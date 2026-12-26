# Experimental builds

*The normal release does not have the switch yet, so the first time you install it from the experimental release.*

The newest changes, before they are ready for everyone. **Off unless you turn it on.** They are not tried as much as
the normal builds, and **Microsoft Defender or your antivirus may flag and delete them**. To run a flagged one you
have to tell Defender to stop checking the app's folder.

**What that costs you:** Defender no longer scans anything in that folder. If something harmful ever got in there,
including through a bad update, Defender would not stop it. If you are not comfortable with that, stay on the normal
builds: you miss nothing for long.

## Turn it on

1. Install the normal [latest release](https://github.com/2cey/bimba-mp/releases/latest), if you have not yet.
2. Windows Security > **Virus & threat protection** > under *Virus & threat protection settings*, **Manage settings**
   > **Exclusions** > **Add or remove exclusions** > **Add an exclusion** > **Folder**.
3. Paste this into the address bar and press **Select Folder**:

   ```
   %LOCALAPPDATA%\Programs\Bimba-Multiplayer
   ```

   Exclude only this folder. Never exclude Downloads, your user folder or a whole drive, and never turn Defender off.
4. In Bimba-Multiplayer: **Settings** > **Experimental builds** > on > **Save**.
5. Close and reopen the app, then press the version button, bottom right. The version then ends in `exp`.

**No "Experimental builds" setting yet?** Do steps 2 and 3, then download **Bimba-Multiplayer-Setup.exe** from the
[experimental release](https://github.com/2cey/bimba-mp/releases/tag/experimental), run it, and do steps 4 and 5.

Another antivirus has its own exclusion list: add the same folder there.

Friends can stay on the normal build. An experimental host never pushes its build to someone who hasn't turned this on.

## Turn it off

1. Flip **Experimental builds** off on the start screen, under the FL Studio picker (or in **Settings**).
2. Run the normal `Bimba-Multiplayer-Setup.exe` again to go back now. Otherwise you move over at the next normal
   release that is newer than what you have.
3. Remove the exclusion in Windows Security.

## Why they get flagged

Flags like `Wacatac.B!ml` are a guess by a machine-learning model (`ml`), not a match with known malware. Bimba-Multiplayer
looks like what those models are trained to distrust:

- it is **not code signed**, and each build is a new file almost nobody has run;
- it **loads its own DLL into FL Studio** and calls FL's functions, which is how it syncs your project;
- it **hooks FL's window messages**, **starts hidden helper programs** and **connects PCs over the internet**;
- it **downloads new versions of itself**.

The verdict changes from one build to the next even when the code barely changes, so some builds pass and some don't.

## Why you can believe it is a false positive, and where that stops

- All the source is [in this repository](https://github.com/2cey/bimba-mp). You can read it and
  [build it yourself](README.md#build-it-yourself).
- Each experimental release lists what Microsoft flagged and links every file's VirusTotal result.
- The app installs an update only if it is signed with the publisher's key and every file matches the signed list.

None of this **proves** a flagged file is harmless. It means you are trusting this project and the person who publishes
it. If Defender flags something that the release notes don't list, or anything outside the app's folder, don't allow
it: delete the folder, remove the exclusion and [open an issue](https://github.com/2cey/bimba-mp/issues).
