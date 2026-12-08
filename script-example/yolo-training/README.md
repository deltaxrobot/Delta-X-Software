# Train a head/tail detector

This folder travels with your images and labels. The training computer needs Python 3.11 and a compatible GPU driver. The camera and Delta X Software can stay on the collection computer.

## Prepare the images

1. In Delta X Software open **Vision → Parts → YOLO**. Click **Collect images…**, choose a dataset folder on first use, then click **Capture frame**. Use the crop and perspective correction you plan to use during inference.
2. Select the **Class** or use **+** to add one. Drag a tight box, click the **head**, then click the **tail**. The annotation saves automatically. Click **Add object** for the next part. Use the same physical feature as the head every time. Choose **Mark as empty** to save a reviewed background example. Finish labeling all visible parts in an image before exporting it. The first saved annotation makes that image eligible for training.
3. Include both ends facing the camera from different directions, especially pairs rotated 180°, and sample different positions, lighting and backgrounds. Include empty scenes. Keep a separate set from a later capture session for the final test. A visually symmetric part needs a visible distinguishing feature to learn head versus tail.
4. Click **Export training kit…** and copy the whole exported folder to the GPU computer. Keep `images/`, `labels/`, `classes.txt`, this guide, `train_pose.py` and `requirements.txt` together.

## Review collected images

Open **Vision → Parts → YOLO → Browse images…** or select **Gallery** during collection. Click a thumbnail to select it. Use Shift to select a range, or Command on Mac and Ctrl on Windows to pick individual images. **Exclude** removes the selection from labeling and training. To bring images and their original labels back, switch **In dataset** to **Excluded**, select the thumbnails and click **Restore**. Double-click an included image to label it after stopping collection.

**Auto-filter** is on by default. It checks saved images when you open Gallery or Collect, and checks new conveyor images as they arrive. It moves near-identical views to **Excluded**, keeping a representative. To filter empty views, use **Learn empty belt** or mark a clear image **Mark as empty**. Labeled images, reviewed backgrounds and manually restored images stay in the dataset. You can turn Auto-filter off for this folder. Exclusions are reversible and take effect in the training kit.

### Delete unwanted images

Select images in **Gallery** and press **Delete** or click **Move to Trash**. To clean up every excluded image at once, choose **Excluded → Trash all excluded**. In **Trash**, **Restore** returns selected images and labels to their previous view. To reclaim disk space, use **Delete selected…** or **Empty Trash…** and confirm. Images in Trash are skipped during training and export.

## Collect from a moving conveyor

1. Set **Vision → Image → Crop** to the belt portion where a whole part fits. Use the lighting, focus and perspective settings you plan to use for detection.
2. Click **Collect images…**. Run the belt at working speed and let the crop clear. Click **Learn empty belt**. Keep parts, hands and tools out of the crop until **Start** becomes available.
3. Click **Start** and feed parts through the crop. Collection works before you have a trained model or an encoder. The software compares camera frames to the learned belt, follows objects across the crop and selects a clear view of each passage. Several parts can share one saved image. **Skip similar views** also filters recent near-identical shots within this collection run. Clear it to keep a sample from each eligible passage.
4. Watch the saved count during a short trial. An empty belt should leave the count unchanged. If a fast part moves through the crop between samples, raise the frame rate in **Capture settings** or widen the crop along the direction of travel. Start at 12 FPS. Match exposure to belt speed so the moving edges stay sharp.
5. Click **Stop**, then **Label**. The captured images appear in the dataset as **Unlabeled**. Label every visible part before exporting. For an intentional background example, use **Capture frame** on a clear belt and **Mark as empty**.

Learn the empty belt again after moving the camera, changing Crop, or changing the lighting. Printed belts, strong moving reflections, overlapping parts and parts that blend into the belt can affect selection. Check a few saved frames against the physical belt when changing the setup.

## Train on a GPU computer

Open a terminal in the copied folder. Create a Python environment and activate it.

**Windows PowerShell**

```powershell
py -3.11 -m venv .venv
.\.venv\Scripts\Activate.ps1
```

**Linux**

```bash
python3.11 -m venv .venv
source .venv/bin/activate
```

Install the CUDA build of PyTorch and torchvision that supports the GPU driver. Choose the installer command for your platform and driver. [PyTorch installation selector](https://pytorch.org/get-started/locally/)

With the environment active, install the training tools and check CUDA availability.

```bash
python -m pip install -r requirements.txt
python -c "import torch; print('CUDA available:', torch.cuda.is_available())"
python train_pose.py --check
python train_pose.py
```

The default uses GPU 0, Ultralytics 8.4.36 and YOLO26n-pose pretrained weights. Allow internet access for the initial weights download, or pass a local file with `--model path/to/yolo26n-pose.pt`. Use `--batch 4` for a smaller GPU, or `--device cpu` for a local smoke test. Each run gets its own folder under `runs/`. A fixed seed selects separate training and validation images and keeps examples of each observed class in training. The script prints the path to the verified **weights/head-tail.pt** when finished.

Each run writes **validation-heading.json** alongside its split lists. At 25% detection confidence, a match requires the same class and at least 50% box overlap (IoU). The report counts missed boxes and overlapping, ambiguous matches separately. For unique matches it counts missing directions, reversals over 90°, and the mean absolute angular error for measurable directions. The endpoint rules match the desktop preview. Inspect these counts together: a small angular error can describe only a few usable parts. Test on a later capture session to check performance under new conditions.

## Return to the camera

1. Copy **head-tail.pt** back to the camera computer. In **Vision → Parts → YOLO**, load it through the model file picker.
2. Place a part inside the crop. The direction arrow should point from its tail to its head. Rotate the part 180° while keeping the same face up. Confirm that the arrow reverses and still points at the same physical end.
3. Repeat on images from the held-out capture session. Count wrong-way arrows and missing directions separately from missed boxes. If it consistently reverses a class, check the head/tail order in those annotations. Add varied examples and retrain.

## Dataset format

`classes.txt` contains one class per line, starting with class ID 0. Images can be PNG or JPEG and must have unique base names. For each reviewed `images/name.png` or `images/name.jpg`, `labels/name.txt` contains one YOLO pose row per part:

```text
class_id center_x center_y width height head_x head_y 2 tail_x tail_y 2
```

Coordinates are normalized to the image dimensions. Visibility 2 means visible. An empty label file means reviewed background. A missing label file means unreviewed and is skipped. On the training computer, `train_pose.py` generates train/validation lists and the dataset YAML with two ordered landmarks. The dataset follows the [Ultralytics pose format](https://docs.ultralytics.com/datasets/pose/).
